# Dependency and compatibility matrix

Verified on the target machine on 2026-11-08: Windows 11 Home build 26300 x64, Intel Core i3-1115G4 (2 cores / 4 threads), 7.7 GB RAM, Intel UHD Graphics (no CUDA), D: 196 GB free, C: 26 GB free.

## Toolchain

| Component | Version (pinned) | Source / install | License | Windows support | Notes |
|---|---|---|---|---|---|
| MSVC | 14.44.35207 (VS 2022 Build Tools 17.14) | `winget Microsoft.VisualStudio.2022.BuildTools`, VCTools workload | Microsoft Build Tools license | Native | Official Qt 6.11 binaries are built with MSVC 2022. The Build Tools license allows building open-source software; commercial or organizational use may require a Visual Studio license. Check this for your organization. |
| osv-scanner (development only, `scripts/scan_deps.ps1`) | 2.7.1 (`osv-scanner_windows_amd64.exe`, SHA-256 `7121dcf4…5800`, equal to the published one) | GitHub release of google/osv-scanner | Apache-2.0 | Native | Not shipped; results in `docs/SECURITY_SCAN.md` |
| Impeccable design skill (development only, `.claude/skills/impeccable`) | commit `fd00b34ef636a3b69b82e500b18370664dc9274e` (2026-12-04), skill 4.13.1 | `git clone` github.com/pbakaus/impeccable → `<tools>/skills-src/impeccable`; SKILL.md + references copied, no `scripts/` engine, no hooks, no live mode ([SKILLS_REVIEW.md](SKILLS_REVIEW.md)) | Apache-2.0 | — | Never shipped; telemetry off |
| Taste Skill (development only, `.claude/skills/taste-skill`) | commit `952435f63acece7d2fcb4b4d3c1786c1c43603e0` (2026-11-27), 2.5.1 | `git clone` github.com/leonxlnx/taste-skill → `<tools>/skills-src/taste-skill`; SKILL.md (hooks block removed) + references only, no assets or scripts (owner 2026-12-05) | MIT | — | Never shipped; for web pages only |
| Windows SDK | 10.0.26100.0 | Same installer | Microsoft | — | |
| CMake | 3.31.6-msvc6 | Bundled with Build Tools | BSD-3-Clause | — | Presets v6 require ≥ 3.25 |
| Ninja | Bundled with Build Tools | — | Apache-2.0 | — | |
| vcpkg | tag `2026.10.16` (commit `9eec002d`), manifest mode | `git clone` → `%EDA_TOOLS_ROOT%\vcpkg` (this PC: `<tools>\vcpkg`) | MIT | — | Baseline pinned in `vcpkg-configuration.json` |
| Python (optional) | 3.13.5 + pyarrow 22.0.0 | Pre-installed | PSF / Apache-2.0 | — | Used only by the cross-language IPC test; the app does not need Python |

## Libraries

| Library | Version | How consumed | License | Maintenance | Phase 0 use |
|---|---|---|---|---|---|
| **Qt Base / Widgets / Gui / Test** | 6.11.3 (msvc2022_64) | Official binaries fetched by `scripts/fetch_qt.py`, each archive SHA-1-verified against download.qt.io | LGPL-3.0 / GPL / Commercial | 6.11 standard support until 2027-03 | Application UI, Qt Test helpers |
| Qt Declarative (QML/Quick) | 6.11.3 | Same | LGPL-3.0 / GPL / Commercial | | Qt Graphs smoke test only |
| **Qt Graphs** | 6.11.3 | Same | **GPL-3.0-only OR Commercial** (from Qt's SBOM) | Active (the replacement for Qt Charts/DataVis3D) | Smoke test only; **not linked into the app** |
| Qt Quick 3D, Qt Shader Tools | 6.11.3 | Same | Quick3D: **GPL-3.0-only OR Commercial** | | Needed by 3D Qt Graphs |
| **DuckDB** | **1.5.6** | Official prebuilt `libduckdb-windows-amd64.zip`, SHA-256 `44cf5958…fe96a` pinned in `scripts/fetch_duckdb.py` | MIT | Very active | Engine, through the **stable C API only** (`DUCKDB_API_NO_DEPRECATED`) |
| **Apache Arrow C++** | **25.0.1** (from vcpkg baseline 2026.10.16; vcpkg `master` already has 26.0.1) | vcpkg `arrow`, `default-features: false` (core + IPC; no Parquet/CSV/compute/filesystem), static, release CRT | Apache-2.0 | Very active | C Data Interface import, RecordBatch, IPC file read/write, LZ4/ZSTD codecs |
| ↳ Arrow's transitive deps | boost-filesystem/multiprecision/system, openssl, thrift, re2, zstd, lz4, snappy, brotli, bzip2, zlib, utf8proc, gflags, uriparser, xsimd, mimalloc | Pulled in unconditionally by the vcpkg port | BSL-1.0, Apache-2.0, BSD, MIT, zlib | | Most are unused at runtime; they are linked statically (see risk R5) |
| **Eigen** | 5.0.1 | vcpkg `eigen3` (header-only) | MPL-2.0 | Active | Moments over Arrow buffers (`Eigen::Map`) |
| **GoogleTest** | 1.18.0 | vcpkg `gtest` | BSD-3-Clause | Active | Unit/integration tests |
| SQLite | 3.53.4 (port revision 2) | vcpkg `sqlite3` without default features | Public domain (`blessing`) | Active | Reads SQLite files (`src/data/import/SourceTables`); opened read-only, never written |
| Boost.Math | 1.92.0 | vcpkg `boost-math` (explicit manifest dependency; header-only) | BSL-1.0 | Active | Statistical distributions and quadrature for the Statistics tab (`src/analytics/StatMath`, checked against SciPy by `eda_unit_stats`; also `dep_eigen_boost`) |

## Version choices and why

* **DuckDB 1.5.6 rather than 2.0.0.** 2.0.0 was released on 2026-10-21, a new major line that was 2.5 weeks old when this was pinned. 1.5.6 is a mature patch release, and its C API marks the Arrow conversion functions used here (`duckdb_data_chunk_to_arrow`, `duckdb_to_arrow_schema`, `duckdb_result_get_arrow_options`) as **stable as of v1.5.6** (previously "unstable"). Moving to 2.0.x is low-risk because only the stable C API is used; re-run the test suite and benchmarks when upgrading.
* **Qt 6.11.3 rather than 6.8 LTS or 6.12.0.** Open-source 6.8 LTS patches are commercial-only now. 6.11.3 is the newest patch of a supported line; 6.12.0 is a fresh .0 release.
* **aqtinstall is not used.** aqtinstall 3.3.0 (latest) cannot read the per-toolchain repository layout Qt introduced in 6.11 (`qt6_6113/qt6_6113_msvc2022_64/Updates.xml`). `scripts/fetch_qt.py` reads the same official metadata, verifies SHA-1 and falls back across the official mirror list when a mirror truncates a download (observed once during setup).
* **Release-only vcpkg triplet (`x64-windows-static-md-release`).** This halves the one-time dependency build on a 2-core machine. As a consequence, a `Debug` configuration is refused by CMake; use the `relwithdebinfo` preset for debugging.

## Not adopted (and why)

| Candidate | Reason |
|---|---|
| Polars / pandas in-process | Replaced by DuckDB per plan v2; a second dataframe engine would duplicate memory and code |
| Qt Charts / Qt Data Visualization | Deprecated in favour of Qt Graphs (plan v2). Same GPL-3.0/commercial licensing, so there is no license advantage. |
| spdlog / fmt | The structured JSON-Lines logger is about 150 lines; no measured benefit justified a dependency |
| Arrow Parquet/Acero/compute | DuckDB already reads and writes Parquet and does the compute; adding them would increase build time for no benefit |
| nanoarrow (lighter alternative to Arrow C++) | Viable and much smaller. Arrow C++ was requested explicitly. Revisit if build size or time becomes a problem (see risk R5). |

## Python ML worker environment (Phase 6, not used in Phase 0)

Already installed in system Python 3.13: scikit-learn 1.7.0, xgboost 3.0.2, lightgbm 4.7.0, numpy 2.3.5, pandas 2.2.3, pyarrow 22.0.0. Missing: CatBoost, imbalanced-learn, Optuna, PyTorch (CPU). Phase 6 will create a dedicated, pinned virtual environment (lockfile) instead of using the system interpreter.

## Licensing actions before any distribution

1. **Qt Graphs / Qt Quick 3D are GPL-3.0-only or commercial.** Decided in ADR-013 (accepted 2026-11-25): the app is MIT and uses Qwt for 2D charts. Qt Graphs stays in the dependency smoke test and is never linked into `EDAWorkbench.exe`.
2. If Qt Base/Widgets is used under LGPL-3.0, link Qt dynamically (as done here), ship Qt's license texts and allow users to replace the Qt DLLs.
3. Produce a third-party notice file from the vcpkg SBOMs (`vcpkg_installed/*/share/*/copyright`) and the Qt SBOMs (`Qt/6.11.3/msvc2022_64/sbom/*.spdx`).

## SBOM (v1.4c)

`scripts/make_sbom.py` writes a CycloneDX 1.6 list into every package (`licenses/SBOM.cdx.json`, copy in `dist/`). It is built from the files in the folder, Qt's SPDX files, the vcpkg manifest with vcpkg's SPDX files, and a table in the script (DuckDB, Qwt, miniz, icons, fonts, NSIS; the AI pack's Python packages). Packaging stops on a program file of no listed component. The test `package_sbom` fails on a licence that is neither pre-approved nor named here.

Licences it reports that are **not in the pre-approved list** (all permissive or public-domain-like):

| Where | Licences |
|---|---|
| Fonts | OFL-1.1, OFL-1.1-RFN |
| Third-party code that Qt compiles into its DLLs (from Qt's SPDX files; it ships with Qt) | FTL (FreeType, offered as "FTL OR GPL-2.0-only": used under FTL), IJG (libjpeg), Libpng / libpng-2.0, Unicode-3.0 (Unicode data), Imlib2, X11, HPND, HPND-sell-variant, MIT-open-group, ICC-License, Lcs-Telegraphics (wintab), BSD-3-Clause-with-PCRE2-Binary-Like-Packages-Exception, SHA1-Public-Domain |
| vcpkg static libraries | bzip2-1.0.6, blessing (SQLite, public domain) |

`dxcompiler.dll` and `dxil.dll` (Microsoft's DirectX shader compiler; `dxil.dll` is closed source) were copied by `windeployqt` into the packages up to v1.0-rc4 without a record here. The app draws with Qt Widgets and compiles no shaders: from v1.4c they are left out (`--no-system-dxc-compiler`).

## Microsoft Visual C++ runtime in the packages
`package.ps1` copies the DLLs of `VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT` next to the exe. It takes only the release folder, never `debug_nonredist`, which Microsoft says must not be distributed. It stops if a copy differs from its source or has no valid Microsoft signature. The Universal CRT is part of Windows 10 and 11 and is not copied.

What Microsoft's pages say (read 2026-12-01):
* [Redistribution list of Visual Studio 2022](https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution): unmodified files of `VC\redist` may be distributed with a program, "if you have a validly licensed copy" of Visual Studio Community, Professional or Enterprise 2022.
* [Redistributing Visual C++ files](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files): the DLLs may also be put in the app's folder. Microsoft advises against it because Windows Update does not update such copies: **a fixed runtime needs a new app package**.

**Settled (owner, 2026-12-08, QUESTIONS #50):** the DLLs ship app-local, only inside our app folder or setup, for use with this app. Colleagues may receive the app zip or the setup; nobody passes the DLLs on separately. Before any public release, setup.exe also runs Microsoft's official `vc_redist.x64.exe` ([RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md)).

## Licence inventory (the app is MIT)

Policy:
* The app is MIT.
* Allowed: MIT, BSD, Apache-2.0, ISC and Zlib.
* Also allowed, by the project owner's decision of 2026-11-25: MPL-2.0 (unmodified use only), BSL-1.0, PSF (PSF-2.0) and CNRI-Python (`regex`, required by transformers). The equivalent permissive notices MIT-CMU, 0BSD and CC0, found inside numpy and pillow, are recorded as such.
* LGPL is allowed only with dynamic linking.
* Nothing GPL, research-only or non-commercial ships in the app. No cloud APIs.
* Recorded 2026-11-25.

### Native application (`EDAWorkbench.exe`)

| Component | Version | Licence | How it ships |
|---|---|---|---|
| Qt Base / Gui / Widgets / Svg | 6.11.3 | LGPL-3.0 | Dynamic DLLs (windeployqt: `Qt6Svg.dll`, `qsvg`, `qsvgicon`), replaceable; ship Qt licence texts |
| Qt Network + Schannel TLS backend (v1.3 K1, ADR-017) | 6.11.3 | LGPL-3.0 | Dynamic DLLs (`Qt6Network.dll`, `tls/qschannelbackend.dll`), replaceable; used only by `AiClient` (cloud AI with the user's own key). TLS is Windows Schannel: no OpenSSL and no `qopensslbackend.dll` shipped (`package.ps1` fails if one appears). |
| Lucide icons | 1.71.0 (zip SHA-256 `9877bc74…1718`) | ISC; Feather-derived icons MIT | 38 unmodified SVGs compiled in as Qt resources; `LICENSE-lucide.txt` ships with them (`src/ui/icons/README.md`) |
| DuckDB | 1.5.6 | MIT | `duckdb.dll` |
| Apache Arrow C++ | 25.0.1 | Apache-2.0 | Static |
| ↳ boost-filesystem/system/multiprecision | vcpkg 2026.10.16 | BSL-1.0 | Static |
| ↳ openssl | vcpkg 2026.10.16 | Apache-2.0 | Static |
| ↳ thrift, xsimd, mimalloc, utf8proc, uriparser, gflags | vcpkg 2026.10.16 | Apache-2.0 / BSD-3-Clause / MIT / MIT / BSD-3-Clause / BSD-3-Clause | Static |
| ↳ zstd, lz4, snappy, brotli, bzip2, zlib, re2 | vcpkg 2026.10.16 | BSD-3-Clause / BSD-2-Clause / BSD-3-Clause / MIT / bzip2-1.0.6 (BSD-style) / Zlib / BSD-3-Clause | Static |
| Eigen | 5.0.1 | MPL-2.0 (unmodified, header-only) | Compiled in |
| Monocypher | 4.0.2 (`third_party/monocypher-4.0.2`, from monocypher.org, tarball SHA-256 `38d07179…0879c`; only `monocypher.c/.h` and `monocypher-ed25519.c/.h`, unmodified) | BSD-2-Clause or CC0-1.0 (dual; we use BSD-2-Clause) | Compiled in (SHA-512 and Ed25519 for signed release manifests, `core/SignedManifest`, `eda_sign`) |
| SQLite | 3.53.4 | Public domain (`blessing`) | Static |
| Boost.Math | 1.92.0 | BSL-1.0 | Header-only |
| **Fonts for Settings → Appearance**: Roboto 2.138, Source Sans 3 3.052R | GitHub releases: googlefonts/roboto-2 `v2.138` `roboto-unhinted.zip` (SHA-256 `70f64c71…a728`), adobe-fonts/source-sans `3.052R` `TTF-source-sans-3.052R.zip` (`1b0dd1ec…3d21`); full values and per-file hashes in `third_party/fonts/README.md` (computed locally, the releases publish no digest) | Roboto **Apache-2.0**; Source Sans 3 **SIL OFL 1.1 with the Reserved Font Name 'Source'** (so it must stay unmodified) | 6 static TTF files (2.2 MB), bundled unmodified as Qt resources; the licence texts ship with them. Segoe UI is only used from Windows and never shipped. |
| **Chart palettes** (plot style, `src/ui/theme/PlotStyle.cpp`) | colour values only, typed in: Okabe & Ito 2008 (published colour values); viridis, 8 even samples (matplotlib `_cm_listed`); ColorBrewer Set2, Dark2, Paired (colorbrewer2.org); d3 category10 (d3-scale-chromatic) | viridis **CC0**; ColorBrewer **Apache-2.0**; d3-scale-chromatic **ISC**; Okabe-Ito: facts, no licence | No code or file is copied, only the hex values; ColorBrewer attribution: "Colors from www.ColorBrewer.org by Cynthia A. Brewer, Geography, Pennsylvania State University." |
| **Fonts**: Inter 4.1, JetBrains Mono 2.304, Space Grotesk 2.0.0 (design system) | GitHub releases `Inter-4.1.zip` (SHA-256 `9883fdd4…b11e`), `JetBrainsMono-2.304.zip` (`6f6376c6…7bbf`), `SpaceGrotesk-2.0.0.zip` (`53b41557…cabffd`); full values and per-file hashes in `third_party/fonts/README.md` (the releases publish no digest, so the hashes are computed locally) | **SIL OFL 1.1**, no Reserved Font Names | 9 static TTF files (2.6 MB), bundled unmodified as Qt resources (`src/ui/fonts.qrc`); the licence texts ship with them. OFL allows bundling with any software as long as the fonts are not sold on their own. |
| Cleanlab (label worker, v1.2e; owner decision 2026-11-26) | **2.9.0** exactly (wheel SHA-256 `9a317d9b…f4e`) | Apache-2.0 at this release (tag `v2.9.0` LICENSE = wheel LICENSE); earlier releases AGPL-3.0, never used | Python label-worker env only (uv, hashed lock), not linked into the app. numpy's wheel includes CC0-1.0 parts (public-domain dedication), see the session log. |
| **miniz** (Phase 1, Excel import) | **3.1.2**, GitHub release `miniz-3.1.2.zip` (SHA-256 `f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a` = the release asset digest) | MIT (`third_party/miniz-3.1.2/LICENSE`) | Vendored unmodified (`miniz.c`, `miniz.h`), static library `eda_miniz`: reads .xlsx zip parts (`src/data/import/Xlsx.cpp`). Our own XML scanner reads the sheet, shared strings and styles. |
| **Qwt** (Phase V, ADR-013; pin approved by the owner 2026-11-25) | **6.3.0**, SourceForge `qwt-6.3.0.zip` (7,946,594 bytes; MD5 `1a6dae3ea388e4152a10e39516c83dac` = SourceForge's published MD5; SHA-256 `268d8d41974d263014fea13168324452f41e02880db573794f559995a4e11331`, checked by `install_dependencies.ps1 -Stage qwt`) | Qwt License 1.0 = LGPL-2.1 with exceptions (read from the zip's `COPYING`; installed as `share/qwt/LICENSE-Qwt-1.0.txt`) | **DLL** (`qwt.dll`), built unmodified by `cmake/qwt/CMakeLists.txt` against our Qt 6.11.3: Plot, Widgets, Svg, Polar on; OpenGL, Designer plugin, examples off. Not via the vcpkg `qwt` port: that port depends on vcpkg's own `qtbase` and our triplet is static, so it would link a second, static Qt into Qwt. Runtime needs Qt6 Widgets/Gui/Core/Svg/Concurrent/PrintSupport (all LGPL-3.0). Test `app_imports_no_gpl_qt` fails if the app imports Qt Graphs/Charts/DataVis/Quick 3D/Quick/QML. |
| **NSIS** (per-user setup, v1.4a) | **3.13** (2026-09-27), SourceForge `nsis-3.13.zip` (2,363,925 bytes; MD5 `530e3623c077cba879ed2ae6e13be362` = SourceForge's file feed; SHA-256 `ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8`, checked by `install_dependencies.ps1 -Stage nsis`) | **zlib/libpng** (`COPYING`, shipped as `licenses/NSIS-COPYING.txt`). Its bzip2 (BSD-style) and LZMA (CPL-1.0) modules are **not used**: `installer.nsi` fixes zlib compression | Portable zip in the tools folder, nothing installed. Its small program (exehead) and dialog graphics are part of `EDAWorkbench-v<version>-setup.exe` |
| **llama.cpp** (v0.2 assistant, Spike C; not shipped yet) | **b12329** (2026-11-12), GitHub release asset `llama-b12329-bin-win-cpu-x64.zip` (25,098,940 bytes, SHA-256 `0867c46f4116084cb6e25c0951c6330a8cd860c54b4fd7da0353649875d59a65` = the release asset digest; checked by `install_dependencies.ps1 -Stage llama`) | MIT (`LICENSE` at tag b12329, installed as `LICENSE-llama.cpp.txt`) | Official prebuilt CPU binaries, unmodified, run as a separate `llama-server` process (not linked). Every b-build is marked pre-release since the `v1.0.0` tag, which carries no binaries; pinned to a build two weeks old (QUESTIONS.md). |
| **LLVM OpenMP runtime** (`libomp.dll`, inside the llama.cpp zip) | as shipped with b12329 | Apache-2.0 WITH LLVM-exception (`LICENSE-LLVM-OpenMP` in the zip) | Loaded by llama.cpp only. |
| **Qwen3-4B GGUF** (model, Spike C) | `Qwen/Qwen3-4B-GGUF` @ `bc640142c66e1fdd12af0bd68f40445458f3869b`, `Qwen3-4B-Q4_K_M.gguf` 2,497,280,256 bytes, SHA-256 `7485fe6f11af29433bc51cab58009521f205840f5b4ae3a32fa7f92e8534fdf5` (python_fm_worker/models.lock.json; fetched by `-Stage models`) | Apache-2.0 (card metadata and `LICENSE` file of the repo) | Downloaded once to `<tools>/models`, used offline. Not in the repo or the release zip. |
| **Qwen3.5-4B and Granite 4.1 3B GGUF** (models, Ask re-run 1.4d; **not shipped, not used by the app**) | `ggml-org/Qwen3.5-4B-GGUF` @ `8d43d974efc48399cb58957ad49c8b26bf5a109c` (3,032,091,584 bytes); `ibm-granite/granite-4.1-3b-GGUF` @ `ab4701481089b58a082ef63cc1cee738887293ff` (2,099,501,664 bytes); SHA-256 in python_fm_worker/models.lock.json | Apache-2.0 (card metadata of both repos) | Downloaded once to `<tools>/models` for `scripts/spikes/run_assistant_spike.ps1` |
| **Nemotron 3 Nano 4B GGUF** (model, Spike F, AI week W4b: **no-go; not offered, not shipped**) | `nvidia/NVIDIA-Nemotron-3-Nano-4B-GGUF` @ `ba223d14e45525f7fae81db77ea8cabeb2fc6c25`, `NVIDIA-Nemotron3-Nano-4B-Q4_K_M.gguf` 2,837,072,864 bytes, SHA-256 in python_fm_worker/models.lock.json (`optional_download: true`) | NVIDIA Nemotron Open Model License (owner decision: optional download only, never bundled, licence accepted first) | Fetched only when named with `fetch_models.py --only`; no NOTICE line because the app does not offer it |
| **Strands Decider 2B v21 + Qwen3.5-2B-Base** (models, Spike E, AI week W4c: **no-go; not shipped, not used by the app**) | `StrandsAgents/strands-decider-2B-hobson-v21` @ `5c9d44fdeb3bc2de8f0d0340f79b7b801671315b` (head 4,213,224 bytes, LoRA adapter 67,324,872 bytes); `Qwen/Qwen3.5-2B-Base` @ `b1485b2fa6dfa1287294f269f5fb618e03d52d7c` (4,548,221,488 bytes); SHA-256 in python_fm_worker/models.lock.json (equal to the checkpoint's provenance.json) | Apache-2.0 (card metadata of both repos) | Downloaded once to `<tools>/models` and `<tools>/hf_home` for `scripts/spikes/decider_spike.py` |

The exact versions of the transitive libraries come from the vcpkg SBOMs (`vcpkg_installed/*/share/*/copyright`). Phase 7 generates `THIRD_PARTY_NOTICES` from them.

### Not shipped (development and tests only)

| Component | Licence | Use |
|---|---|---|
| Qt Graphs, Qt Quick 3D, Qt Declarative | GPL-3.0-only / Commercial (Graphs, Quick3D); LGPL-3.0 (Declarative) | `tests/dependency` smoke test only; never linked into the app (ADR-010, ADR-013) |
| GoogleTest 1.18.0 | BSD-3-Clause | Test runner |
| MSVC Build Tools, Windows SDK | Microsoft licences | Toolchain |
| CMake, Ninja, vcpkg | BSD-3-Clause, Apache-2.0, MIT | Build |
| GitHub CLI 2.105.0 | MIT | Repository operations (in `<tools>/gh`) |

### Optional Python ML worker (`python_worker`, exact pins in `requirements.lock`)

The licences below were read from the installed packages' metadata on 2026-11-25 (`importlib.metadata` in `python_worker/.venv`).

| Licence | Packages |
|---|---|
| BSD (2/3-Clause or "BSD License") | numpy (also 0BSD/MIT/Zlib/CC0 parts), scipy, pandas, scikit-learn, joblib, threadpoolctl, sklearn-compat, networkx, sympy, mpmath, click, cloudpickle, contourpy, cycler, fsspec, jinja2, markupsafe, kiwisolver, python-dateutil, pygments, colorama, pip-tools |
| Apache-2.0 | pyarrow, xgboost, catboost, tzdata, packaging (or BSD-2) |
| Apache-2.0 + BSD/MIT/ISC/Zlib/BSL parts | torch (CPU wheel) |
| MIT | duckdb 1.5.6 (2026-12-02: runs the scripts of File > Export recipe as code in the tests; not shipped), pandera 0.36.0 with pydantic, pydantic-core, typeguard, typing-inspect, typing-inspection, annotated-types, mypy-extensions (2026-12-02: run the check scripts of Data > Validation rules in the tests; not shipped), lightgbm, imbalanced-learn, optuna, alembic, sqlalchemy, mako, colorlog, plotly, narwhals, graphviz (Python bindings only), fonttools, filelock, pyparsing, pyyaml, six, build, pyproject_hooks, setuptools, wheel, pip, pytest, pluggy, iniconfig |
| MIT-CMU | pillow |
| PSF-2.0 | matplotlib, typing_extensions |
| MPL-2.0 AND MIT | tqdm (unmodified) |

### Tier 1 model environment (`python_fm_worker`, Spike A; exact pins and hashes in `requirements.lock`)

Created with uv; no system Python is used. The licences were read from installed metadata on 2026-11-25, and `python_fm_worker/tests/test_env.py` checks them on every run.

| Component | Version | Licence | Note |
|---|---|---|---|
| uv | 0.13.7 | MIT OR Apache-2.0 | Portable, `<tools>/uv`. Zip SHA-256 `0cdc5b38…e021` matches the release's `.sha256` file and the API digest |
| CPython (uv-managed) | 3.12.16 | PSF-2.0 | `<tools>/python`; uv verifies the download |
| granite-tsfm | 0.3.12 | Apache-2.0 | TTM-r2 and TSPulse code (`tsfm_public`) |
| chronos-forecasting | 2.3.2 | Apache-2.0 | Chronos-Bolt code |
| torch | 2.11.0+cpu | BSD-3-Clause | CPU wheel, no CUDA |
| transformers, accelerate, tokenizers, safetensors, huggingface_hub, hf-xet, datasets | 5.22.2, 1.15.0, 0.23.3, 0.8.0, 2.4.0, 1.8.0, 5.2.0 | Apache-2.0 | |
| regex | 2026.11.9 | Apache-2.0 AND CNRI-Python | CNRI-Python allowed on 2026-11-25 |
| xgboost, pyarrow, numpy, pandas, scikit-learn, scipy | 3.4.1, 25.0.1, 2.5.4, 3.1.1, 1.7.2, 1.18.1 | Apache-2.0 / Apache-2.0 / BSD (+0BSD/MIT/Zlib/CC0) / BSD-3 / BSD-3 / BSD | Baselines and data |
| other transitive packages | see the lock | MIT, BSD, ISC (shellingham), PSF-2.0 (typing_extensions), MPL-2.0+MIT (tqdm) | |

Packages are resolved with `--exclude-newer 2026-11-11`, so nothing in the lock is less than two weeks old when pinned.

### Label & Improve environment (`python_label_worker`, Spike D; exact pins and hashes in `requirements.lock`)

Created with uv (`install_dependencies.ps1 -Stage label`), resolved with `--exclude-newer 2026-11-13`. Licences read from installed metadata on 2026-11-27; `python_label_worker/tests/test_env.py` checks them on every run (`dev_loop -Mode labelworker`). Not shipped; a worker for Phase U only if Spike D is go.

| Component | Version | Licence | Note |
|---|---|---|---|
| torch, torchvision | 2.13.0, 0.28.0 | Apache-2.0 AND Apache-2.0 WITH LLVM-exception AND BSD-2-Clause AND BSD-3-Clause AND BSL-1.0 AND MIT / BSD | CPU wheels; 2.13.0 fixes CVE-2025-3000 (final polish F4, 2026-12-09) |
| transformers, tokenizers, safetensors, huggingface_hub, hf-xet | 5.23.0, 0.23.3, 0.8.0, 2.4.0, 1.8.0 | Apache-2.0 | Text towers and SigLIP image towers |
| open_clip_torch, timm, ftfy | 3.3.0, 1.0.31, 6.3.1 | MIT / Apache-2.0 / Apache-2.0 | OpenCLIP ViT-B/32 |
| umap-learn, pynndescent, numba, llvmlite | 0.5.12, 0.7.0, 0.68.1, 0.50.0 | BSD-3 / BSD-2 / BSD-2 / BSD-2 AND Apache-2.0 WITH LLVM-exception | Reduction. Numba without its optional TBB plugin (`tbbpool*.pyd`), whose DLL is not in the wheel |
| scikit-learn, scipy, joblib, threadpoolctl | 1.9.1, 1.18.1, 1.6.0, 3.8.0 | BSD-3-Clause | HDBSCAN, silhouette |
| pillow | 13.0.0 | MIT-CMU | Image decoding; 13.0.0 fixes the 2026 advisories (final polish F4) |
| pyarrow, numpy, pandas | 25.0.1, 2.5.4, 3.1.1 | Apache-2.0 / BSD (+0BSD/MIT/Zlib/CC0) / BSD-3 | |
| other transitive packages | see the lock | MIT, BSD, ISC (shellingham), PSF-2.0 (typing_extensions), MPL-2.0+MIT (tqdm), Apache-2.0 AND CNRI-Python (regex) | |

**AI pack** (`python_label_worker/requirements-pack.lock`, redistributed; every binary checked 2026-11-30, QUESTIONS #24). Same versions as above, without PyTorch, transformers and the image packages:

| Component | Version | Licence | Notes |
|---|---|---|---|
| ONNX Runtime | 1.32.0 | MIT | `ThirdPartyNotices.txt` is kept. Eigen: MPL-2.0, unmodified. Mbed TLS: Apache-2.0 or GPL, used under Apache-2.0. |
| flatbuffers, protobuf | 25.12.19, 7.36.2 | Apache-2.0, BSD-3-Clause | Needed by ONNX Runtime |
| GCC runtime inside the OpenBLAS DLLs of NumPy 2.5.4 and SciPy 1.18.1 | as shipped | GPL-3.0-or-later WITH GCC-exception-3.1 | **Exception approved by the owner (2026-11-30)** for these unmodified wheels only; their licence files are kept |
| Microsoft runtime DLLs in the wheels (`msvcp140*`, `vcomp140`) | as shipped | Visual C++ redistributable files | |
| CPython (python-build-standalone, through uv) | 3.12.16 | PSF-2.0; bundled libraries as listed in its `LICENSE.txt` | Copied without Tcl/Tk, pip, tests and headers |
| tokenizers | 0.23.3 | Apache-2.0 | Its Hugging Face client (`huggingface-hub`, `hf-xet`, httpx, …) is left out: unused network code, and `hf-xet` has Unicode-3.0 parts that are not pre-approved. The licences in its SBOM are all permissive. |
| pypdf | 6.21.4 | BSD-3-Clause | Text of PDF files; pure Python, no required dependencies; its optional extras (cryptography, brotli, …) are left out |
| Drain3 (vendored core: `drain.py`, `simple_profiler.py`) | 0.9.11 (sdist SHA-256 `9ab4b140…125f75`) | MIT (Copyright 2020-2022 IBM and the Drain3 contributors; `LICENSE.txt` kept next to the files) | Log templates, v1.2 U5. Licence audit 2026-12-15: `LICENSE.txt`, `setup.py` (`license='MIT'`, SPDX MIT) and PKG-INFO agree. Published only as an sdist, so the two modules are copied unmodified into `python_label_worker/eda_label_worker/_vendor/drain3` (the pack installs wheels only; a test checks their release hashes). Its persistence modules (jsonpickle, Kafka, Redis) and `masking.py` are not used. QUESTIONS #100 |
| cachetools | 6.2.6 | MIT | Drain's LRU cluster cache (v1.2 U5); pure Python |
| Other packages | see the lock | as in the table above | |
| Not shipped: PyTorch | — | Intel OpenMP and MKL (custom terms) | Development environment only (Spike D, parity test) |

**ONNX Runtime telemetry** (checked 2026-11-30, wheel 1.32.0). Its `Privacy.md` says that official builds have telemetry on by default, and describes an uploader (1DS). What this Windows wheel contains:
* No Windows networking DLL is imported (`dumpbin /imports`), and the WinHTTP, WinINet and Winsock names and the uploader's endpoint do not occur in its files. `scripts/package_aipack.ps1` stops if an ONNX Runtime file imports a networking DLL.
* It writes Windows trace events (ETW, provider `Microsoft.ML.ONNXRuntime`). They are recorded only when something on the PC collects them, which can include Windows' own diagnostics, depending on its settings.
* The worker sets `ORT_DISABLE_TELEMETRY=1` before loading it (this stops the uploader in builds that have one; ETW ignores it) and calls `disable_telemetry_events()`, which turns off the non-essential events. A minimal start-up event may come before that call. Check all of this again for every new ONNX Runtime version.

Embedding models (registry `python_fm_worker/models.lock.json`, pinned by `scripts/pin_models.py` from the Hugging Face API, fetched and verified by `-Stage models` on 2026-11-27; not in the repo or the release):

| Key | Repo @ revision | Size | Licence |
|---|---|---|---|
| minilm-l6-v2 | `sentence-transformers/all-MiniLM-L6-v2` @ `1110a243` | 91.6 MB | Apache-2.0 |
| minilm-l6-v2-onnx (text grouping worker, AI pack) | the same repo and revision, its own `onnx/model.onnx` (SHA-256 `6fd5d72f…`) and `tokenizer.json` | 90.9 MB | Apache-2.0 |
| bge-small-en-v1.5 | `BAAI/bge-small-en-v1.5` @ `5c38ec7c` | 134.4 MB | MIT |
| multilingual-e5-small | `intfloat/multilingual-e5-small` @ `614241f6` | 492.8 MB | MIT |
| siglip-base-224 | `google/siglip-base-patch16-224` @ `7fd15f06` | 812.7 MB | Apache-2.0 |
| siglip2-base-224 | `google/siglip2-base-patch16-224` @ `75de2d55` | 1,500.8 MB | Apache-2.0 |
| openclip-b32-laion2b | `laion/CLIP-ViT-B-32-laion2B-s34B-b79K` @ `1a25a446` | 605.1 MB | MIT |

### Spike E environment (`<tools>/spike_envs/decider`, AI week W4c; exact pins and hashes in `scripts/spikes/decider/requirements.lock`)

Created with uv from `scripts/spikes/decider/requirements.in` (`strands-decider==0.4.0`); used only by `dev_loop.ps1 -Mode spike -PyEnv decider`. **Not shipped** (it needs PyTorch). Licences read from installed metadata on 2026-12-06: Apache-2.0 (strands-decider 0.4.0, transformers 5.26.0, peft 0.22.0, accelerate 1.16.0, huggingface_hub 2.6.0, safetensors 0.8.0, tokenizers 0.23.3, hf-xet, kernels, opentelemetry-api), torch 2.15.0+cpu (BSD-style with Apache-2.0 parts; see "Not shipped: PyTorch"), BSD (torchvision, numpy, networkx, sympy, mpmath, jinja2, click, psutil, starlette, uvicorn, websockets, fsspec, idna, httpx2, httpcore2, python-dotenv, pygments, colorama, markupsafe), MIT (fastapi, pydantic, pydantic-core, anyio, typer, rich, pyyaml, h11, markdown-it-py, mdurl, watchfiles, filelock, setuptools, tomlkit, truststore, annotated-types, annotated-doc, typing-inspection, httptools), MIT-CMU (pillow), MPL-2.0 AND MIT (tqdm), ISC (shellingham), Apache-2.0 AND CNRI-Python (regex), PSF-2.0 (typing-extensions), Apache-2.0 OR BSD-2-Clause (packaging).

### Planned AI providers (spikes; nothing is shipped until a spike is "go")

| Component | Licence to verify at pin time | Note |
|---|---|---|
| Granite TTM-r2, Granite TSPulse (IBM) | Apache-2.0 | `ibm-research/ttm-research-r2` is rejected (research-only weights) |
| Chronos-Bolt tiny/mini/small (Amazon) | Apache-2.0 | |
| Kumo-Forecast | Unverified | Spike B must confirm a permissive, commercial-use licence before any download |
| llama.cpp; Qwen3-4B GGUF | MIT; Apache-2.0 | Spike C |

