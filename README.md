# EDA Workbench

A Windows desktop app for exploring, checking and preparing tabular data, time series and texts.
It finds data problems with evidence, draws charts and dashboards, runs statistical tests and prepares data for machine learning.
Everything runs on your own PC, offline, and your source files are never changed. The optional Assistant is off by default; it can run on your PC or, with your own API key, on a cloud model you choose.

![A line chart of the machine sensors sample with a moving average, a linear trend, an expected range and change points](assets/readme/hero.png)

**AI: Off / Local / Cloud (your own free key).** Off is the default; Local runs a model on your PC; Cloud uses a provider you choose, with your own key (several have free keys).

## Highlights

* **Import almost anything:** CSV, Excel, Parquet, JSON, SQLite and DuckDB files, folders of files, log files, tables from Word files, and text documents (as documents, paragraphs or chunks).
* **Data checks with evidence:** a full audit with a data health score, and one-click fixes that each make a new version of the dataset.
* **Fast on large data:** measured: 50 million rows on an 8 GB laptop profile, 100 million on a workstation (see [Scale](#scale)); charts are summarised before they are drawn and say so.
* **Start with a sample, one click per feature:** ten tiles on the Start page each load a built-in sample and open one feature; an eight-step tour; the command palette (Ctrl+Shift+P) finds features by other words too ("trend", "DBSCAN", "theme").
* **Chart gallery with Customize on every chart:** line, area, column, pie, donut, rose, radar, bubble, waterfall, combo, KPI cards and more, a chart-type switcher, trend tools (moving average, linear or LOESS trend with slope and R², expected range, change points, % change) and saved styles.
* **Dashboards:** pages of charts, KPI cards and slicers, with cross-filtering, drill-down and an Auto dashboard.
* **Statistics in plain words:** the recommended test first, with the effect size and the assumption checks explained.
* **Machine learning preparation:** splits by time or group with a leak check, a model advisor that compares a baseline with three models, and pipelines exported as Python code.
* **Discover:** clusters (k-means, mixtures, HDBSCAN, DBSCAN) with a profile, unusual rows with their reasons and a 2-D map of the rows; text features and patterns, near-duplicates, search by meaning and fields filled in by the Assistant; log levels and message templates.
* **Text health:** a score for a text column with cards for duplicates, empty texts, broken characters, personal data and more, each fix a new dataset version.
* **Texts and labels:** group similar texts by meaning, label rows with rules and find labels that are probably wrong.
* **Themes:** light, dark, Glass Light and Glass Dark, and a theme editor with a live contrast check.
* **Optional Assistant, local or with your own key:** ask questions about your data, make a chart from a sentence and have a chart explained. Every number it writes is checked, the same way whichever model answers.
* **Reproducible:** every step is a recipe that can be exported as a Python script and notebook, or replayed from the command line.

## See it work (built-in samples)

| Dashboard cross-filter | Trend tools |
|---|---|
| ![A dashboard of the machine sensors sample, filtered by one machine and then another](assets/readme/dashboard.gif) | ![Trend tools turned on one by one on a line chart](assets/readme/trends.gif) |
| **Find groups and the map of rows** | **Glass themes** |
| ![Groups of the customers sample, their profile and the 2-D map coloured by group](assets/readme/groups.gif) | ![The Start page in Standard, Glass Light and Glass Dark](assets/readme/glass.gif) |

![Text health on the support tickets sample: a score and cards with fixes](assets/readme/text-health.png)

Text health on the support tickets sample. "Improve with Assistant" asks the Assistant for a plan; it shows a lock here because no model is set up.

## Scale

**Measured: 50M rows on an 8 GB laptop profile (every operation), 100M rows on a workstation (every operation)**, on 2026-12-19/20, with the machine sensors sample:

| Operation | 8 GB laptop profile, 50M rows | Workstation, 100M rows |
|---|---|---|
| Import (Parquet) | 26.1 s | 6.9 s |
| Column profile | 15.9 s | 2.9 s |
| Histogram | 1.3 s | 448 ms |
| Group-by bar | 2.1 s | 584 ms |
| Time series open | 9.0 s | 3.7 s |
| Time series zoom (p95) | 80 ms | 82 ms |
| Dashboard (4 tiles) | 26.7 s | 10.3 s |
| Quality checks | 12 min | 14 min |
| Full audit | 16 min | 28 min |
| Compare (drift) | 65.1 s | 57.3 s |
| k-means (all rows assigned) | 73.6 s | 89.0 s |
| Peak memory of the app | 4.5 GB | 30 GB |

The 8 GB laptop profile is 4 cores with DuckDB limited to 2 threads and 3 GB (spilling to disk); the workstation profile is 32 cores and 64 GB, on an AMD EPYC 9754 shared with a running simulation, data on a hard disk. It scales because DuckDB keeps the data by column and spills to disk when memory runs out, and every chart is aggregated before it is drawn. At 100M rows on the laptop profile the quality checks and the audit ran out of memory; at 1 billion rows the workstation imported the data and drew histograms and bars, but not every chart within the five-minute wait.

## Requirements

* Windows 10 (version 1903 or newer) or Windows 11, 64-bit
* 4 processor cores and 8 GB of memory
* No graphics card needed, and no AVX2: any x64 processor from about 2009 on works
* No administrator rights needed

## Download and install

Download one of these from the Releases page:

* `EDAWorkbench-<version>-win64.zip`: unpack it anywhere and run `EDAWorkbench.exe`, or
* `EDAWorkbench-<version>-setup.exe`: installs for your user only, with a Start menu entry.

The app is not signed yet, so Windows SmartScreen may say "Windows protected your PC" the first time. Click **More info**, then **Run anyway**.

Two optional extras:

* **AI pack** (`EDAWorkbench-<version>-aipack-win64.zip`, about 250 MB): unpack it into the program folder. It adds text grouping, PDF import, label checks, model comparison and Help answers found by meaning.
* **Assistant** (about 2.5 GB; 16 GB of memory recommended): install it from **Help > Install Assistant…** in the app.

Without them, those features show a lock with the reason, and everything else works. The [step-by-step guide](STEP_GUIDE.md) walks through a first project, and [FEATURES.md](FEATURES.md) lists every feature with what it needs.

![Gallery charts (donut and column) on the customers sample](assets/readme/gallery.png)

## AI features: bring your own key

The Assistant is **Off** until you choose. At the first start (and any time in **Settings > AI**) you pick one of three modes:

* **Off:** no model runs and nothing is sent.
* **Local:** a model on your PC (**Help > Install Assistant…**, about 2.5 GB once). Nothing leaves this PC.
* **Cloud, with your own key:** Anthropic, OpenAI, Google Gemini, Groq, Cerebras, OpenRouter, Mistral or any OpenAI-compatible service. Several have free keys; Settings > AI links to each one's key page, with a dated note on its free limits and on whether it may train on what you send.

Each user brings their own key. The app ships with no key, never embeds one, and stores yours only in Windows Credential Manager: never in a project, a log, the report, an export or a recipe. Only what the project's data-sharing level allows is sent (level 1, the default: column names, types and computed aggregates; level 2 adds the most frequent values; level 3 row text, only after you agree per feature). The first request shows you exactly what will be sent. Settings > AI > Costs and log lists every call (without its content) with its estimated cost, and a session stops at USD 1.00 until you agree to go on.

Cloud mode also offers extras, each behind its own switch: a data story for the report, an Assistant that may look things up with read-only tools (at most 6 calls, each shown), and a review of a model pipeline.

![Settings > AI with a free-tier cloud provider (dummy key)](assets/readme/ai-settings.png)

## Build from source

You need Visual Studio 2022 (C++ desktop workload), CMake 3.25 or newer, Ninja, PowerShell and a `tools` folder next to (or above) this repository for vcpkg, Qt and the other dependencies.

```powershell
# once: fetch and build the dependencies into ..\tools (or set EDA_TOOLS_ROOT to another folder)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/install_dependencies.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/install_dependencies.ps1 -Stage qwt

# configure once, then build and run the tests
powershell -NoProfile -ExecutionPolicy Bypass -Command ". .\scripts\dev_env.ps1; cmake --preset release"
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/dev_loop.ps1 -Mode build
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/dev_loop.ps1 -Mode quick

# the app
build\release\bin\EDAWorkbench.exe
```

Building and testing need no API key: the AI tests run against a local mock server and never reach the internet.

`scripts/package.ps1` makes the zip; `scripts/make_installer.ps1` makes the setup (after `install_dependencies.ps1 -Stage nsis`). If Visual Studio is missing, `install_dependencies.ps1` prints the command that installs it.

## Privacy

The app sends no telemetry. The Assistant is off by default. Local: nothing leaves this PC. Cloud: only what the chosen level allows is sent, to the provider you chose, under your own account. Apart from Cloud mode, the only download the app ever makes is the Assistant model, when you click Install Assistant.

## Licence

MIT, see [LICENSE](LICENSE). The third-party components and their licences are listed in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) and the `licenses` folder.
