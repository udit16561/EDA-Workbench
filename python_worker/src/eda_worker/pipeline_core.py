"""Runs a pipeline card of the EDA Workbench (AI week part 3): builds one scikit-learn Pipeline per model
candidate from the card's steps, holds out rows first, cross-validates on the rest with the card's splitter,
then fits the best model on all non-holdout rows and scores it on the holdout. Self-contained (numpy,
pyarrow, scikit-learn; LightGBM / XGBoost / CatBoost / Optuna only when installed): the app exports this
file unchanged with the card, and running it gives the same scores (same seed, one thread).

Data: a table with `y` (target), optionally `t` (time, int64 microseconds) and `g` (group, text), and the
inputs f0, f1, ... described by `inputs` = [{"column": "f0", "name": <original name>, "type":
number|category|text|time}]. The card refers to inputs by their original names.

Everything learned from values (medians, categories, encodings, scales, TF-IDF vocabularies, selections) is
learned inside each fold from the training rows only. Features computed before the split (lags, rolling
means, forward fill, the previous target of the seasonal-naive baseline) only look at earlier rows of the
same group.
"""
from __future__ import annotations

import time

MISSING = "(missing)"
MIN_TRAIN, MIN_TEST = 20, 10


class PipelineError(Exception):
    def __init__(self, kind: str, message: str):
        super().__init__(message)
        self.kind = kind


# ---------------------------------------------------------------- data and features before the split

def _order(t, g):
    import numpy as np

    keys = [t] if g is None else [t, g]
    return np.lexsort(keys)  # by group, then time (lexsort: last key first)


def _shift_in_group(values, t, g, k):
    """The value k rows earlier in the same group (time order); NaN where there is none."""
    import numpy as np

    out = np.full(len(values), np.nan)
    order = _order(t, g)
    v = values[order]
    grp = np.zeros(len(v), dtype=np.int64) if g is None else g[order]
    prev = np.full(len(v), np.nan)
    if len(v) > k:
        same = grp[k:] == grp[:-k]
        prev[k:] = np.where(same, v[:-k], np.nan)
    out[order] = prev
    return out


def _rolling_mean_in_group(values, t, g, w):
    """Mean of the last w rows of the group up to this row (past and present only)."""
    import numpy as np

    order = _order(t, g)
    v = values[order]
    grp = np.zeros(len(v), dtype=np.int64) if g is None else g[order]
    res = np.full(len(v), np.nan)
    start = 0
    for i in range(len(v)):
        if i and grp[i] != grp[i - 1]:
            start = i
        lo = max(start, i - w + 1)
        window = v[lo:i + 1]
        window = window[~np.isnan(window)]
        res[i] = window.mean() if len(window) else np.nan
    out = np.full(len(values), np.nan)
    out[order] = res
    return out


def _ffill_in_group(values, t, g):
    import numpy as np

    order = _order(t, g)
    v = values[order].copy()
    grp = np.zeros(len(v), dtype=np.int64) if g is None else g[order]
    for i in range(1, len(v)):
        if np.isnan(v[i]) and grp[i] == grp[i - 1]:
            v[i] = v[i - 1]
    out = np.empty(len(values))
    out[order] = v
    return out


def prepare(columns: dict, inputs: list, card: dict):
    """Returns (x: dict name -> array, kinds: dict name -> number|category|text, y, t, g, prev_y)."""
    import numpy as np

    t = columns.get("t")
    g_raw = columns.get("g")
    g = None if g_raw is None else np.unique(g_raw.astype(str), return_inverse=True)[1]
    y = columns["y"]
    x, kinds = {}, {}
    for i in inputs:
        v = columns[i["column"]]
        x[i["name"]] = v
        kinds[i["name"]] = i["type"]
    dropped = set(card.get("dropped", []))
    for name in list(x):
        if name in dropped:
            del x[name], kinds[name]
    for s in card["steps"]:
        kind, cols, p = s["kind"], s["columns"], s.get("params", {})
        if kind == "date_parts":
            for c in cols:
                if c not in x:
                    continue
                us = np.asarray(x.pop(c), dtype="float64")
                kinds.pop(c)
                ok = np.isfinite(us)
                days = np.where(ok, np.floor(us / 86_400e6), 0).astype("int64")
                dt = days.astype("datetime64[D]")
                year = dt.astype("datetime64[Y]").astype(int) + 1970
                month = dt.astype("datetime64[M]").astype(int) % 12 + 1
                weekday = (days + 3) % 7  # 1970-01-01 was a Thursday; Monday = 0
                hour = np.floor(np.where(ok, us, 0) / 3_600e6) % 24
                for part, val in (("year", year), ("month", month), ("weekday", weekday), ("hour", hour)):
                    x[f"{c}__{part}"] = np.where(ok, val, np.nan).astype(float)
                    kinds[f"{c}__{part}"] = "number"
        elif kind == "ffill_in_group" and t is not None:
            for c in cols:
                if c in x:
                    x[c] = _ffill_in_group(np.asarray(x[c], dtype=float), t, g)
        elif kind == "lags" and t is not None:
            for c in cols:
                if c in x:
                    for k in (int(v) for v in p["lags"].split(",")):
                        x[f"{c}__lag{k}"] = _shift_in_group(np.asarray(x[c], dtype=float), t, g, k)
                        kinds[f"{c}__lag{k}"] = "number"
        elif kind == "rolling_mean" and t is not None:
            for c in cols:
                if c in x:
                    for w in (int(v) for v in p["windows"].split(",")):
                        x[f"{c}__mean{w}"] = _rolling_mean_in_group(np.asarray(x[c], dtype=float), t, g, w)
                        kinds[f"{c}__mean{w}"] = "number"
        elif kind == "ratio" and len(cols) == 2 and cols[0] in x and cols[1] in x:
            a, b = np.asarray(x[cols[0]], dtype=float), np.asarray(x[cols[1]], dtype=float)
            with np.errstate(divide="ignore", invalid="ignore"):
                x[f"{cols[0]}__per__{cols[1]}"] = np.where(b != 0, a / b, np.nan)
            kinds[f"{cols[0]}__per__{cols[1]}"] = "number"
    prev_y = None
    if t is not None:
        if card["task"] == "regression":
            prev_y = _shift_in_group(np.asarray(y, dtype=float), t, g, 1)
        else:
            codes = np.unique(y.astype(str), return_inverse=True)[1].astype(float)
            prev_y = _shift_in_group(codes, t, g, 1)
    return x, kinds, y, t, g, prev_y


# ---------------------------------------------------------------- splits

def holdout_split(validation: str, y, t, g, share: float, seed: int, classes: bool):
    """(model rows, holdout rows), chosen before anything is fitted."""
    import numpy as np

    rows = np.arange(len(y))
    rng = np.random.default_rng(seed)
    if validation == "random":
        if classes:
            hold = []
            for c in np.unique(y):
                idx = rows[y == c]
                n = int(round(len(idx) * share))
                hold.extend(rng.permutation(idx)[:n].tolist())
            hold = np.sort(np.array(hold, dtype=np.int64))
        else:
            hold = np.sort(rng.permutation(rows)[:int(round(len(rows) * share))])
    elif validation == "group":
        groups = np.unique(g)
        n = max(1, int(round(len(groups) * share)))
        held = rng.permutation(groups)[:n]
        hold = rows[np.isin(g, held)]
    else:
        cut = np.quantile(t, 1 - share, method="lower")
        later = t > cut
        if validation == "chronological":
            hold = rows[later]
        else:
            groups = np.unique(g)
            n = max(1, int(round(len(groups) * share)))
            held = rng.permutation(groups)[:n]
            hold = rows[later & np.isin(g, held)]
            keep = rows[~later & ~np.isin(g, held)]
            return keep, hold
    keep = np.setdiff1d(rows, hold)
    return keep, hold


def cv_splits(validation: str, splitter: str, folds: int, gap: int, y, t, g, seed: int, classes: bool):
    """(train, test) index pairs over the model rows (local indices)."""
    import numpy as np
    from sklearn.model_selection import GroupKFold, KFold, StratifiedKFold, TimeSeriesSplit

    rows = np.arange(len(y))
    if splitter == "StratifiedKFold":
        smallest = np.unique(y, return_counts=True)[1].min()
        cv = StratifiedKFold(folds, shuffle=True, random_state=seed) if smallest >= folds else KFold(folds, shuffle=True, random_state=seed)
        return list(cv.split(rows, y))
    if splitter == "KFold":
        return list(KFold(folds, shuffle=True, random_state=seed).split(rows))
    if splitter == "GroupKFold":
        return list(GroupKFold(min(folds, len(np.unique(g)))).split(rows, groups=g))
    order = np.argsort(t, kind="stable")
    if splitter == "TimeSeriesSplit":
        out = []
        for tr, te in TimeSeriesSplit(folds, gap=gap).split(order):
            out.append((order[tr], order[te]))
        return out
    # GroupTimeSeriesSplit: later blocks of time, and the test groups are never trained on
    out = []
    groups = np.unique(g)
    dealt = {grp: i % folds for i, grp in enumerate(np.random.default_rng(seed).permutation(groups))}
    fold_of = np.array([dealt[v] for v in g])
    for i, (tr, te) in enumerate(TimeSeriesSplit(folds, gap=gap).split(order)):
        tr, te = order[tr], order[te]
        out.append((tr[fold_of[tr] != i], te[fold_of[te] == i]))
    return out


# ---------------------------------------------------------------- the sklearn pipeline of one candidate

def _frequency_encoder():
    import numpy as np
    from sklearn.base import BaseEstimator, TransformerMixin

    class FrequencyEncoder(BaseEstimator, TransformerMixin):
        """Share of the training rows with the same value (0 for values not seen in training)."""

        def fit(self, X, y=None):
            X = np.asarray(X, dtype=object)
            self.shares_ = []
            for j in range(X.shape[1]):
                vals, counts = np.unique(X[:, j].astype(str), return_counts=True)
                self.shares_.append(dict(zip(vals, counts / len(X))))
            return self

        def transform(self, X):
            X = np.asarray(X, dtype=object)
            return np.column_stack([[s.get(str(v), 0.0) for v in X[:, j]] for j, s in enumerate(self.shares_)]).astype(float)

        def get_feature_names_out(self, input_features=None):
            return np.array([f"freq{j}" for j in range(len(self.shares_))], dtype=object)

    return FrequencyEncoder()


def _svd(n_components: int, seed: int):
    """TruncatedSVD with at most as many components as the vocabulary allows (fitted per fold)."""
    from sklearn.base import BaseEstimator, TransformerMixin
    from sklearn.decomposition import TruncatedSVD

    class SafeSVD(BaseEstimator, TransformerMixin):
        def __init__(self, n_components=50, random_state=0):
            self.n_components, self.random_state = n_components, random_state

        def fit(self, X, y=None):
            k = max(1, min(self.n_components, X.shape[1] - 1, X.shape[0] - 1))
            self.svd_ = TruncatedSVD(n_components=k, random_state=self.random_state).fit(X)
            return self

        def transform(self, X):
            return self.svd_.transform(X)

    return SafeSVD(n_components, seed)


def _estimator(model_id: str, classes: bool, seed: int, params: dict):
    from sklearn.dummy import DummyClassifier, DummyRegressor
    from sklearn.ensemble import (ExtraTreesClassifier, ExtraTreesRegressor, HistGradientBoostingClassifier,
                                  HistGradientBoostingRegressor, RandomForestClassifier, RandomForestRegressor)
    from sklearn.linear_model import LogisticRegression, Ridge

    p = dict(params)
    if model_id == "dummy":
        return DummyClassifier(strategy="most_frequent") if classes else DummyRegressor()
    if model_id == "linear":
        return (LogisticRegression(max_iter=2000, class_weight="balanced", C=p.get("C", 1.0)) if classes
                else Ridge(alpha=p.get("alpha", 1.0)))
    if model_id == "random_forest":
        kw = dict(n_estimators=100, min_samples_leaf=p.get("min_samples_leaf", 5), max_depth=p.get("max_depth"), n_jobs=1, random_state=seed)
        return RandomForestClassifier(class_weight="balanced", **kw) if classes else RandomForestRegressor(max_features=1 / 3, **kw)
    if model_id == "extra_trees":
        kw = dict(n_estimators=100, min_samples_leaf=p.get("min_samples_leaf", 5), max_depth=p.get("max_depth"), n_jobs=1, random_state=seed)
        return ExtraTreesClassifier(class_weight="balanced", **kw) if classes else ExtraTreesRegressor(**kw)
    if model_id == "hist_gradient_boosting":
        kw = dict(early_stopping=False, learning_rate=p.get("learning_rate", 0.1), max_leaf_nodes=p.get("max_leaf_nodes", 31), random_state=seed)
        return HistGradientBoostingClassifier(class_weight="balanced", **kw) if classes else HistGradientBoostingRegressor(**kw)
    if model_id == "lightgbm":
        import lightgbm as lgb

        kw = dict(n_estimators=200, learning_rate=p.get("learning_rate", 0.05), num_leaves=p.get("num_leaves", 31), n_jobs=1,
                  random_state=seed, verbose=-1, deterministic=True, force_row_wise=True)
        return lgb.LGBMClassifier(class_weight="balanced", **kw) if classes else lgb.LGBMRegressor(**kw)
    if model_id == "xgboost":
        import xgboost as xgb

        kw = dict(n_estimators=200, learning_rate=p.get("learning_rate", 0.1), max_depth=p.get("max_depth", 6), n_jobs=1, random_state=seed,
                  tree_method="hist")
        return xgb.XGBClassifier(**kw) if classes else xgb.XGBRegressor(**kw)
    if model_id == "catboost":
        import catboost as cb

        kw = dict(iterations=300, learning_rate=p.get("learning_rate", 0.1), depth=p.get("depth", 6), thread_count=1, random_seed=seed,
                  verbose=False, allow_writing_files=False)
        return cb.CatBoostClassifier(auto_class_weights="Balanced", **kw) if classes else cb.CatBoostRegressor(**kw)
    raise PipelineError("unknown_model", f"unknown model '{model_id}'")


def build_pipeline(model_id: str, names: list, kinds: dict, card: dict, seed: int, params: dict | None = None):
    """The Pipeline of one candidate over the feature matrix whose columns are `names`."""
    from sklearn.compose import ColumnTransformer
    from sklearn.feature_extraction.text import TfidfVectorizer
    from sklearn.feature_selection import SelectKBest, mutual_info_classif, mutual_info_regression
    from sklearn.impute import SimpleImputer
    from sklearn.pipeline import Pipeline, make_pipeline
    from sklearn.preprocessing import OneHotEncoder, RobustScaler, StandardScaler, TargetEncoder

    classes = card["task"] == "classification"
    linear = model_id == "linear"
    step_of = {}
    for s in card["steps"]:
        for c in s["columns"]:
            step_of.setdefault(c, []).append(s)
    has = lambda c, k: any(s["kind"] == k for s in step_of.get(c, []))  # noqa: E731
    parts = []
    for j, c in enumerate(names):
        kind = kinds[c]
        base = c.split("__")[0]
        if kind == "number":
            fill = [SimpleImputer(strategy="median", add_indicator=has(base, "missing_indicator"), keep_empty_features=True)]
            if linear:
                fill.append(RobustScaler() if has(base, "robust_scaler") else StandardScaler())
            parts.append((f"n{j}", make_pipeline(*fill), [j]))
        elif kind == "category":
            const = has(c, "constant")
            imp = SimpleImputer(strategy="constant", fill_value=MISSING) if const or not has(c, "most_frequent") else SimpleImputer(strategy="most_frequent")
            if has(c, "target_encoding_cv"):
                parts.append((f"te{j}", make_pipeline(SimpleImputer(strategy="constant", fill_value=MISSING),
                                                      TargetEncoder(target_type="auto", cv=5, shuffle=True, random_state=seed)), [j]))
                if has(c, "frequency"):
                    parts.append((f"fq{j}", make_pipeline(SimpleImputer(strategy="constant", fill_value=MISSING), _frequency_encoder()), [j]))
            else:
                parts.append((f"oh{j}", make_pipeline(imp, OneHotEncoder(handle_unknown="ignore", sparse_output=False)), [j]))
        elif kind == "text":
            svd = 50 if card.get("budget") == "quick" else 100
            for s in step_of.get(c, []):
                if s["kind"] in ("tfidf", "minilm"):
                    mx = int(s.get("params", {}).get("max_features", "5000"))
                    parts.append((f"tx{j}", make_pipeline(TfidfVectorizer(max_features=mx, ngram_range=(1, 2)), _svd(svd, seed)), j))
    prep = ColumnTransformer(parts, remainder="drop", sparse_threshold=0.0)
    steps = [("prepare", prep)]
    for s in card["steps"]:
        if s["kind"] == "mutual_information_top_k":
            k = int(s["params"]["k"])
            score = mutual_info_classif if classes else mutual_info_regression
            steps.append(("select", SelectKBest(lambda X, y: score(X, y, random_state=seed), k="all" if k <= 0 else k)))
    steps.append(("model", _estimator(model_id, classes, seed, params or {})))
    return Pipeline(steps)


class _SelectGuard:
    """SelectKBest needs k <= features: set after the preparation knows how many there are."""

    @staticmethod
    def fix(pipe, X, y):
        if "select" in pipe.named_steps:
            n = pipe.named_steps["prepare"].fit(X, y).transform(X[:1]).shape[1]
            if pipe.named_steps["select"].k != "all" and pipe.named_steps["select"].k > n:
                pipe.named_steps["select"].k = "all"


# ---------------------------------------------------------------- metrics

def metrics(names: list, classes: bool, y_true, y_pred, proba=None, labels=None) -> dict:
    import numpy as np
    from sklearn import metrics as m

    out = {}
    for name in names:
        if name == "balanced_accuracy":
            out[name] = float(m.balanced_accuracy_score(y_true, y_pred))
        elif name == "f1_macro":
            out[name] = float(m.f1_score(y_true, y_pred, average="macro", zero_division=0))
        elif name in ("average_precision", "roc_auc"):
            if proba is None:
                out[name] = float("nan")
                continue
            present = np.unique(y_true)
            if len(labels) == 2:
                pos = labels[1]
                score = proba[:, 1]
                if len(present) < 2:
                    out[name] = float("nan")
                    continue
                out[name] = float(m.average_precision_score(y_true == pos, score) if name == "average_precision" else m.roc_auc_score(y_true == pos, score))
            else:
                y_bin = np.column_stack([y_true == c for c in labels])
                keep = y_bin.any(axis=0) & ~y_bin.all(axis=0)
                if not keep.any():
                    out[name] = float("nan")
                    continue
                f = m.average_precision_score if name == "average_precision" else m.roc_auc_score
                out[name] = float(f(y_bin[:, keep], proba[:, keep], average="macro"))
        elif name == "mae":
            out[name] = float(m.mean_absolute_error(y_true, y_pred))
        elif name == "rmse":
            out[name] = float(np.sqrt(m.mean_squared_error(y_true, y_pred)))
        elif name == "mape_safe":
            y_t = np.asarray(y_true, dtype=float)
            ok = np.abs(y_t) > 1e-9 * max(1.0, float(np.max(np.abs(y_t))) if len(y_t) else 1.0)
            out[name] = float(np.mean(np.abs((y_t[ok] - np.asarray(y_pred)[ok]) / y_t[ok]))) if ok.any() else float("nan")
    return out


HIGHER = {"balanced_accuracy": True, "f1_macro": True, "average_precision": True, "roc_auc": True, "mae": False, "rmse": False, "mape_safe": False}


# ---------------------------------------------------------------- run

SEARCH = {  # Thorough: a small space per model, searched inside the training folds only
    "linear": {"C": [0.1, 1.0, 10.0], "alpha": [0.1, 1.0, 10.0]},
    "random_forest": {"max_depth": [None, 8, 16], "min_samples_leaf": [1, 5, 20]},
    "extra_trees": {"max_depth": [None, 8, 16], "min_samples_leaf": [1, 5, 20]},
    "hist_gradient_boosting": {"learning_rate": [0.05, 0.1, 0.2], "max_leaf_nodes": [15, 31, 63]},
    "lightgbm": {"learning_rate": [0.03, 0.05, 0.1], "num_leaves": [15, 31, 63]},
    "xgboost": {"learning_rate": [0.05, 0.1, 0.2], "max_depth": [4, 6, 8]},
    "catboost": {"learning_rate": [0.05, 0.1], "depth": [4, 6, 8]},
}


def run(columns: dict, inputs: list, card: dict, checkpoint=lambda stage: None) -> dict:
    """The whole card: returns the result dict (scores per fold, holdout, importances)."""
    import numpy as np

    t0 = time.perf_counter()
    seed = int(card.get("seed", 20261203))
    classes = card["task"] == "classification"
    val = card["validation"]
    x, kinds, y, t, g, prev_y = prepare(columns, inputs, card)
    if classes:
        y = np.array([MISSING if v is None else str(v) for v in y], dtype=object)
    else:
        y = np.asarray(y, dtype=float)
    names = list(x)
    if not names:
        raise PipelineError("no_features", "no inputs are left after the drops of the card")
    X = np.empty((len(y), len(names)), dtype=object)
    for j, c in enumerate(names):
        X[:, j] = x[c] if kinds[c] in ("category", "text") else np.asarray(x[c], dtype=float)
    keep, hold = holdout_split(val["kind"], y, t, g, float(val.get("holdout_share", 0.2)), seed, classes)
    if len(keep) < MIN_TRAIN + MIN_TEST or len(hold) < MIN_TEST:
        raise PipelineError("too_few_rows", f"{len(keep)} rows to train and {len(hold)} to hold out: too few")
    yk, tk, gk = y[keep], None if t is None else t[keep], None if g is None else g[keep]
    splits = cv_splits(val["kind"], val["splitter"], int(val["folds"]), int(val.get("gap", 0)), yk, tk, gk, seed, classes)
    splits = [(tr, te) for tr, te in splits if len(tr) >= MIN_TRAIN and len(te) >= MIN_TEST]
    if len(splits) < 2:
        raise PipelineError("invalid_split", "fewer than two folds have enough rows")
    labels = sorted(np.unique(yk)) if classes else None
    metric_names = card["metrics"]
    primary = metric_names[0]
    deadline = t0 + float(card.get("time_limit_s", 300))

    def fit_score(model_id, params, train, test):
        Xtr, Xte = X[keep][train], X[keep][test]
        if model_id == "seasonal_naive":
            prev = prev_y[keep]
            fallback = (max(set(yk[train].tolist()), key=yk[train].tolist().count) if classes else float(np.mean(yk[train])))
            if classes:
                codes = np.unique(y.astype(str))
                pred = np.array([codes[int(v)] if np.isfinite(v) else fallback for v in prev[test]], dtype=object)
                ptr = np.array([codes[int(v)] if np.isfinite(v) else fallback for v in prev[train]], dtype=object)
            else:
                pred = np.where(np.isfinite(prev[test]), prev[test], fallback)
                ptr = np.where(np.isfinite(prev[train]), prev[train], fallback)
            return metrics(metric_names, classes, yk[test], pred, None, labels), metrics(metric_names, classes, yk[train], ptr, None, labels)
        pipe = build_pipeline(model_id, names, kinds, card, seed, params)
        _SelectGuard.fix(pipe, Xtr, yk[train])
        pipe.fit(Xtr, yk[train])
        proba = proba_tr = None
        if classes and hasattr(pipe, "predict_proba"):
            pr = pipe.predict_proba(Xte)
            full = np.zeros((len(Xte), len(labels)))
            for k, cl in enumerate(pipe.classes_):
                full[:, labels.index(cl)] = pr[:, k]
            proba = full
        return (metrics(metric_names, classes, yk[test], pipe.predict(Xte), proba, labels),
                metrics(metric_names, classes, yk[train], pipe.predict(Xtr), None, labels))

    def cv(model_id, params):
        test, train = [], []
        for tr, te in splits:
            checkpoint("fit")
            a, b = fit_score(model_id, params, tr, te)
            test.append(a)
            train.append(b)
        return test, train

    def mean_of(scores):
        vals = [s[primary] for s in scores if np.isfinite(s[primary])]
        return float(np.mean(vals)) if vals else float("nan")

    results, skipped = [], []
    trials = int(card.get("tuning_trials", 0))
    for cand in card["candidates"]:
        mid = cand["id"]
        if not cand.get("available", True):
            skipped.append({"model": mid, "reason": "library not installed"})
            continue
        if mid == "seasonal_naive" and prev_y is None:
            continue
        if time.perf_counter() > deadline:
            skipped.append({"model": mid, "reason": "time budget used up"})
            continue
        params, tried = {}, 0
        if trials and mid in SEARCH:
            best, grid = None, [{}]
            for k, vs in SEARCH[mid].items():
                if (mid == "linear") and ((k == "C") != classes):
                    continue
                grid = [dict(p, **{k: v}) for p in grid for v in vs]
            rng = np.random.default_rng(seed)
            grid = [grid[i] for i in rng.permutation(len(grid))[:trials]]
            for p in grid:
                if time.perf_counter() > deadline:
                    break
                m_ = mean_of(cv(mid, p)[0])
                tried += 1
                if best is None or (m_ > best[0] if HIGHER[primary] else m_ < best[0]):
                    best = (m_, p)
            params = best[1] if best else {}
        test, train = cv(mid, params)
        results.append({"model": mid, "params": {k: v for k, v in params.items() if v is not None}, "trials": tried,
                        "test": test, "train": train, "mean": mean_of(test),
                        "std": float(np.std([s[primary] for s in test], ddof=1)) if len(test) > 1 else 0.0})
    if not results:
        raise PipelineError("no_models", "no model could be run")
    # the simplest model within one standard error of the best (the list is from simple to complex)
    higher = HIGHER[primary]
    best = max(results, key=lambda r: r["mean"] if higher else -r["mean"])
    se = best["std"] / np.sqrt(len(splits))
    chosen = next(r for r in results if r["model"] != "dummy" and (r["mean"] >= best["mean"] - se if higher else r["mean"] <= best["mean"] + se)) \
        if best["model"] != "dummy" else best
    # the holdout: fit on every model row, score once
    checkpoint("holdout")
    Xk, Xh = X[keep], X[hold]
    holdout, importances = None, []
    if chosen["model"] == "seasonal_naive":
        prev = prev_y[hold]
        fallback = float(np.mean(yk)) if not classes else max(set(yk.tolist()), key=yk.tolist().count)
        codes = np.unique(y.astype(str)) if classes else None
        pred = (np.array([codes[int(v)] if np.isfinite(v) else fallback for v in prev], dtype=object) if classes
                else np.where(np.isfinite(prev), prev, fallback))
        holdout = metrics(metric_names, classes, y[hold], pred, None, labels)
    else:
        from sklearn.inspection import permutation_importance

        pipe = build_pipeline(chosen["model"], names, kinds, card, seed, chosen["params"])
        _SelectGuard.fix(pipe, Xk, yk)
        pipe.fit(Xk, yk)
        proba = None
        if classes and hasattr(pipe, "predict_proba"):
            pr = pipe.predict_proba(Xh)
            proba = np.zeros((len(Xh), len(labels)))
            for k, cl in enumerate(pipe.classes_):
                proba[:, labels.index(cl)] = pr[:, k]
        holdout = metrics(metric_names, classes, y[hold], pipe.predict(Xh), proba, labels)
        repeats = 5
        for s in card["steps"]:
            if s["kind"] == "permutation_importance":
                repeats = int(s.get("params", {}).get("repeats", "5"))
        scoring = {"balanced_accuracy": "balanced_accuracy", "f1_macro": "f1_macro", "mae": "neg_mean_absolute_error",
                   "rmse": "neg_root_mean_squared_error"}.get(primary, "balanced_accuracy" if classes else "neg_mean_absolute_error")
        if time.perf_counter() < deadline:
            pi = permutation_importance(pipe, Xh, y[hold], n_repeats=repeats, random_state=seed, scoring=scoring, n_jobs=1)
            importances = sorted(({"input": n, "mean": float(m_), "std": float(s_)} for n, m_, s_ in zip(names, pi.importances_mean, pi.importances_std)),
                                 key=lambda d: -d["mean"])
    fold_info = []
    for n, (tr, te) in enumerate(splits, start=1):
        info = {"fold": n, "train_rows": int(len(tr)), "test_rows": int(len(te)), "shared_rows": int(len(np.intersect1d(tr, te)))}
        if tk is not None:
            info["train_rows_not_before_test"] = int((tk[tr] >= tk[te].min()).sum()) if val["kind"] != "random" and val["kind"] != "group" else 0
        if gk is not None and val["kind"] in ("group", "chronological_group"):
            info["shared_groups"] = int(len(np.intersect1d(gk[tr], gk[te])))
        fold_info.append(info)
    return {
        "rows": int(len(y)), "model_rows": int(len(keep)), "holdout_rows": int(len(hold)), "features": names,
        "metric": primary, "metrics": metric_names, "higher_is_better": higher, "validation": val["kind"], "splitter": val["splitter"],
        "folds": fold_info, "models": results, "skipped": skipped, "chosen": chosen["model"], "chosen_params": chosen["params"],
        "holdout": holdout, "importances": importances[:30], "seed": seed,
        "seconds": round(time.perf_counter() - t0, 3),
    }


def finite(value):
    """NaN and infinity become None (JSON has no such numbers)."""
    import math

    if isinstance(value, float):
        return value if math.isfinite(value) else None
    if isinstance(value, dict):
        return {k: finite(v) for k, v in value.items()}
    if isinstance(value, (list, tuple)):
        return [finite(v) for v in value]
    return value


def load_parquet(path: str) -> dict:
    """The table as numpy arrays: numbers as float, texts as object (None kept), t as int64."""
    import numpy as np
    import pyarrow as pa
    import pyarrow.parquet as pq

    table = pq.read_table(path)
    out = {}
    for name in table.column_names:
        col = table.column(name)
        if name == "t":
            out[name] = np.asarray(col.cast(pa.int64()).to_numpy(zero_copy_only=False), dtype=np.int64)
        elif pa.types.is_floating(col.type) or pa.types.is_integer(col.type) or pa.types.is_boolean(col.type):
            out[name] = np.asarray(col.cast(pa.float64()).to_numpy(zero_copy_only=False), dtype=float)
        elif pa.types.is_timestamp(col.type) or pa.types.is_date(col.type):
            out[name] = np.asarray(col.cast(pa.timestamp("us")).cast(pa.int64()).to_numpy(zero_copy_only=False), dtype=float)
        else:
            out[name] = np.array(col.cast(pa.string()).to_pylist(), dtype=object)
    return out
