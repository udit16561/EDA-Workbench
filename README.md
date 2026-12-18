# EDA Workbench

A Windows desktop app for exploring, checking and preparing tabular data, time series and texts.
It finds data problems with evidence, draws charts and dashboards, runs statistical tests and prepares data for machine learning.
Everything runs on your own PC, offline, and your source files are never changed. The optional Assistant is off by default; it can run on your PC or, with your own API key, on a cloud model you choose.

![The audit and data health score of the machine sensors sample](assets/readme/audit.png)

## Highlights

* **Import almost anything:** CSV, Excel, Parquet, JSON, SQLite and DuckDB files, folders of files, log files, tables from Word files, and text documents (as documents, paragraphs or chunks).
* **Data checks with evidence:** a full audit with a data health score, and one-click fixes that each make a new version of the dataset.
* **Fast on large data:** millions of rows on an ordinary laptop; charts are summarised before they are drawn and say so.
* **Chart gallery:** line, area, column, pie, donut, rose, radar, bubble, waterfall, combo and KPI cards, with full formatting and five chart themes.
* **Dashboards:** pages of charts, KPI cards and slicers, with cross-filtering, drill-down and an Auto dashboard.
* **Statistics in plain words:** the recommended test first, with the effect size and the assumption checks explained.
* **Machine learning preparation:** splits by time or group with a leak check, a model advisor that compares a baseline with three models, and pipelines exported as Python code.
* **Discover:** clusters with a profile, unusual rows with their reasons and a 2-D map of the rows; text features and patterns, near-duplicates, search by meaning and fields filled in by the Assistant; log levels and message templates.
* **Texts and labels:** group similar texts by meaning, label rows with rules and find labels that are probably wrong.
* **Optional Assistant, local or with your own key:** ask questions about your data, make a chart from a sentence and have a chart explained. Every number it writes is checked, the same way whichever model answers.
* **Reproducible:** every step is a recipe that can be exported as a Python script and notebook, or replayed from the command line.

![A dashboard made with Auto dashboard on the customers sample](assets/readme/dashboard.png)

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
