# EDA Workbench

![Licence: MIT](https://img.shields.io/badge/licence-MIT-blue) ![Platform: Windows 10/11 x64](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-informational) ![Works offline](https://img.shields.io/badge/works-offline-success) ![Pre-release: 1.5.0-rc2](https://img.shields.io/badge/pre--release-1.5.0--rc2-orange)

A Windows desktop app for exploring, checking and preparing tabular data, time series and texts.
It finds data problems with evidence, draws charts and dashboards, runs statistical tests and prepares data for machine learning.
Everything runs on your own PC, offline, and your source files are never changed. The optional Assistant is off by default; it can run on your PC or, with your own API key, on a cloud model you choose.

![A line chart of the machine sensors sample with a moving average, a linear trend, an expected range and change points](assets/readme/hero.png)

> **Pre-release 1.5.0-rc2.** The setup is not code-signed, so Windows SmartScreen may warn. In an 8-hour stress test (2026-12-30) the app's memory grew from 198.2 MB to 226.2 MB (+14.1 %; our limit is 5 %) without a crash; the cause is not known yet.

## AI features

* **Analyst Assistant, for data from any field** (**Explore > Answer**): ask in plain words, such as "Which store has the highest revenue?". It picks the fitting analyses, runs them on all rows, draws the charts and writes an answer that cites its results. It also works with the AI off: built-in rules plan the analyses.
* **Ask Assistant** (Ctrl+K) answers with a checked query and shows it. **Explain this chart** describes what a chart shows. **Chart from a sentence** draws "average price per category as a pie". **Auto dashboard** picks 4 to 6 tiles and needs no model; the Assistant can add a summary sentence.
* **Texts:** Text health scores a text column, and **Improve with Assistant** proposes a plan and pattern rules. The Assistant also fills in fields from each text (order number, amount, …) and suggests names for groups of similar texts.
* **Discover from a sentence:** "cluster these customers into 4 groups" opens clusters, unusual rows or the 2-D map with your choices filled in; you confirm there.
* **Data story and pipeline review** (Cloud only): a draft story for the report with every number checked, and a review of a model pipeline for leaks and weak spots.

**Three modes, your choice:**

| Mode | What it means |
|---|---|
| **Off** (default) | No model runs. |
| **Local** | A model on your own PC, offline after one download (about 2.5 GB). |
| **Cloud, with your own key** | Free presets, within each provider's limits: Google Gemini, Groq, Cerebras, OpenRouter and Mistral. Paid: Anthropic, OpenAI and Google Gemini, each with three tiers: **Economy**, **Balanced** and **Best**. Any other OpenAI-compatible service works too. |

**Privacy:** AI is off by default; in Cloud mode the project's data-sharing level decides what is sent (1, the default: column names, types and computed aggregates; 2: also the most frequent values; 3: row text, after you agree per feature).
Columns you mark as sensitive are never sent to a cloud model, and your key is stored only in Windows Credential Manager.

**Measured on held-out test questions** (not used for tuning; small sets on generated sample data):

| Test | Local model (Qwen3-4B) | Groq free (`gpt-oss-120b`) |
|---|---|---|
| Analyst questions | 26 of 32 (2026-12-29) | 31 of 32 (2026-12-29) |
| Ask Assistant: correct query | 22 of 25 (2026-12-09) | 24 of 25 (2026-12-17) |
| Chart from a sentence | 20 of 22 (2026-12-10) | 18 of 22 (2026-12-18) |
| Fields from texts: correct values | 133 of 144 (2026-12-15) | 142 of 144 (2026-12-18) |

With the AI off, the built-in rules got 25 of 32 analyst questions right (2026-12-22, before their last changes). On one subject, student results, the local model got 8 of 11, below our bar of 75 %. No number the checker could not trace reached an analyst answer. The other providers have not been measured yet, so check important answers yourself.

## Quick start in 60 seconds

1. Download `EDAWorkbench-<version>-setup.exe` from the Releases page and run it (no admin rights needed).
2. Start **EDA Workbench**. On the **Start** page, click a sample tile, for example **Machine sensors sample**.
3. The sample loads and its feature opens: try **Explore**, then **Overview > Run full audit**.
4. Your own file: drag a CSV, Excel or Parquet file onto the window. The source file is never changed.

The [Step guide](STEP_GUIDE.md) walks through every feature.

## Highlights

* **Import almost anything:** CSV, Excel, Parquet, JSON, SQLite and DuckDB files, folders of files, log files, tables from Word files, and text documents (as documents, paragraphs or chunks).
* **Data checks with evidence:** a full audit with a data health score, and one-click fixes that each make a new version of the dataset.
* **Fast on large data:** measured: 100 million rows on an 8 GB laptop profile and on a workstation (see [Scale](#scale)); charts are summarised before they are drawn and say so.
* **Start with a sample, one click per feature:** ten tiles on the Start page each load a built-in sample and open one feature; an eight-step tour; the command palette (Ctrl+Shift+P) finds features by other words too ("trend", "DBSCAN", "theme").
* **Chart gallery with Customize on every chart:** line, area, column, pie, donut, rose, radar, bubble, waterfall, combo, KPI cards and more, a chart-type switcher, trend tools (moving average, linear or LOESS trend with slope and R², expected range, change points, % change) and saved styles.
* **Dashboards:** pages of charts, KPI cards and slicers, with cross-filtering, drill-down and an Auto dashboard.
* **Statistics in plain words:** the recommended test first, with the effect size and the assumption checks explained.
* **Machine learning preparation:** splits by time or group with a leak check, a model advisor that compares a baseline with three models, and pipelines exported as Python code.
* **Discover:** clusters (k-means, mixtures, HDBSCAN, DBSCAN) with a profile, unusual rows with their reasons and a 2-D map of the rows; text features and patterns, near-duplicates, search by meaning and fields filled in by the Assistant; log levels and message templates.
* **Text health:** a score for a text column with cards for duplicates, empty texts, broken characters, personal data and more, each fix a new dataset version.
* **Texts and labels:** group similar texts by meaning, label rows with rules and find labels that are probably wrong.
* **Themes:** light, dark, Glass Light and Glass Dark, and a theme editor with a live contrast check.
* **Ask a question, get an analysis:** the Analyst Assistant and the other [AI features](#ai-features), all optional.
* **Reproducible:** every step is a recipe that can be exported as a Python script and notebook, or replayed from the command line.

## See it work (built-in samples)

| Analyst Assistant: "Which products drive sales?" (retail) | Analyst Assistant: "Does temperature affect yield?" (lab experiment) |
|---|---|
| ![A question about the retail sales sample, answered with cited results and a Pareto chart](assets/readme/analyst-sales.gif) | ![A question about the lab experiment sample, answered with a fitted line and a note that correlation is not causation](assets/readme/analyst-lab.gif) |

**Explore > Answer** with the AI off: the built-in rules plan the analyses, and every number comes from the results.

| Dashboard cross-filter | Trend tools |
|---|---|
| ![A dashboard of the machine sensors sample, filtered by one machine and then another](assets/readme/dashboard.gif) | ![Trend tools turned on one by one on a line chart](assets/readme/trends.gif) |
| **Find groups and the map of rows** | **Glass themes** |
| ![Groups of the customers sample, their profile and the 2-D map coloured by group](assets/readme/groups.gif) | ![The Start page in Standard, Glass Light and Glass Dark](assets/readme/glass.gif) |

![Text health on the support tickets sample: a score and cards with fixes](assets/readme/text-health.png)

Text health on the support tickets sample. "Improve with Assistant" asks the Assistant for a plan; it shows a lock here because no model is set up.

## Scale

**Measured: 100M rows on an 8 GB laptop profile and on a workstation, every operation finished**, on 2026-12-19/20, with the machine sensors sample. All numbers are exact (no sampling); where the app offers a ≈ quick answer it says so:

| Operation | 8 GB laptop profile, 50M rows | 8 GB laptop profile, 100M rows (v1.5) | Workstation, 100M rows |
|---|---|---|---|
| Import (Parquet) | 26.1 s | not re-run | 6.9 s |
| Column profile | 15.9 s | 43.8 s | 2.9 s |
| Histogram | 1.3 s | 2.8 s | 448 ms |
| Group-by bar | 2.1 s | not re-run | 584 ms |
| Time series open | 9.0 s | 11.2 s | 3.7 s |
| Time series zoom (p95) | 80 ms | not re-run | 82 ms |
| Dashboard (4 tiles) | 26.7 s | not re-run | 10.3 s |
| Quality checks | 12 min | 13 min | 14 min |
| Full audit | 16 min | 18 min | 28 min |
| Compare (drift) | 65.1 s | 126.1 s | 57.3 s |
| k-means (all rows assigned) | 73.6 s | 109.3 s (centres refined over all rows) | 89.0 s |
| Peak memory of the app | 4.5 GB | 4.3 GB | 30 GB |

The 8 GB laptop profile is 4 cores with DuckDB limited to 2 threads and 3 GB (spilling to disk); the workstation profile is 32 cores and 64 GB, on an AMD EPYC 9754 shared with a running simulation, data on a hard disk. It scales because DuckDB keeps the data by column and spills to disk when memory runs out, and every chart is aggregated before it is drawn. In v1.4 the quality checks and the audit ran out of memory at 100M rows on the laptop profile; v1.5 finishes them. At 1 billion rows the workstation imported the data in 38.5 minutes, then opened a time series in 18.8 s, a histogram in 2.5 s and a four-tile dashboard in 51.7 s (measured 2026-12-29); the quality checks and the audit were not run at that size.

## Requirements

* Windows 10 (version 1903 or newer) or Windows 11, 64-bit
* 4 processor cores and 8 GB of memory
* No graphics card needed, and no AVX2: any x64 processor from about 2009 on works
* No administrator rights needed

## Download and install

**One application, everything included.** Download `EDAWorkbench-<version>-setup.exe` from the Releases page (about 300 MB) and run it. It installs for your user only (no administrator rights), with a Start menu entry, in about 15 seconds. The AI pack is inside: text grouping, PDF import, label checks, model comparison and Help answers found by meaning work at once. Remove the app in **Settings > Apps > Installed apps**. The uninstaller removes only what the setup wrote; your projects and settings stay.

Installing over an older version is fine. If you unpacked an AI pack zip next to an older version, the setup replaces it.

Builds that are not signed show **Unofficial build** in **Help > About**, and Windows SmartScreen may say "Windows protected your PC" the first time. Click **More info**, then **Run anyway**.

The only extra is the **local Assistant model** (about 2.5 GB; 16 GB of memory recommended). Choose **Local** at the first start, or use **Help > Install Assistant…**. The app downloads it once, checks every file against a pinned SHA-256, and resumes an interrupted download. The [step-by-step guide](STEP_GUIDE.md) walks through a first project, and [FEATURES.md](FEATURES.md) lists every feature with what it needs.

![Gallery charts (donut and column) on the customers sample](assets/readme/gallery.png)

## Set up the AI: Off, Local or Cloud

You choose at the first start, and any time in **Settings > AI**:

* **Off:** no model runs and nothing is sent.
* **Local:** **Help > Install Assistant…** downloads the model once (about 2.5 GB).
* **Cloud:** pick a provider, paste your key and click **Test connection**. Settings > AI links to each provider's key page, with a dated note on its limits and on whether it may train on what you send. For a paid provider you also see dated prices, an estimated cost per question and a running total.

The app ships with no key. Yours is never written to a project, a log, the report, an export or a recipe. The first request shows you exactly what will be sent. **Costs and log** lists every call without its content, and a session stops at USD 1.00 until you agree to go on.

![Settings > AI with a free-tier cloud provider (dummy key)](assets/readme/ai-settings.png)

## Build from source

You need Windows 10 or 11 (64-bit), Git and Visual Studio 2022 Build Tools with the C++ workload. Everything else is fetched by one command, which can be re-run at any time:

```powershell
git clone https://github.com/udit16561/EDA-Workbench.git
cd EDA-Workbench
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1
```

`build.ps1` does these steps in order:
1. It checks the prerequisites and prints the `winget` command for anything that needs administrator rights.
2. It fetches the dependencies into a `tools` folder next to the clone (or `EDA_TOOLS_ROOT`): Qt, DuckDB, the vcpkg packages (about an hour the first time), Qwt, NSIS, a portable uv with its own Python interpreters and the hash-locked Python environments, and the pinned model files.
3. It builds, then runs the quick tests.
4. It makes and tests the setup `dist\EDAWorkbench-<version>-setup.exe`.

`-SkipTests` and `-SkipSetup` shorten it. You need about 60 GB of free disk space. If your network needs a gateway for internet access, set `HTTPS_PROXY` first. The app is then `build\release\bin\EDAWorkbench.exe`.

Building and testing need no API key: the AI tests run against a local mock server and never reach the internet.

## Privacy

The app sends no telemetry. The Assistant is off by default. Local: nothing leaves this PC. Cloud: only what the chosen level allows is sent, to the provider you chose, under your own account. Apart from Cloud mode, the only download the app ever makes is the Assistant model, when you click Install Assistant.

## Licence

MIT, see [LICENSE](LICENSE). The third-party components and their licences are listed in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) and the `licenses` folder.
