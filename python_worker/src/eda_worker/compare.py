"""Model comparison for the model advisor (roadmap 1.3b): cross-validation of a naive baseline and three
models, and the measured leakage audit. Needs only numpy, pyarrow and scikit-learn (also in the AI pack).

Input file (written by the app): `y` (target), `t` (time as whole microseconds), `g` (group as text) and the
inputs, whose names and types are in the manifest. How the folds are built is not a free choice: a `t` column
means that every test row is later than every training row, and a `g` column means that no group is on both
sides. Everything that is learned (medians, scales, categories) is learned inside the model pipeline, from the
training rows of the fold. The worker refuses to run without the five confirmations.
"""
from __future__ import annotations

import time

from eda_worker.job import (EXIT_BAD_INPUT, EXIT_DATA, EXIT_TRAIN, MANIFEST_VERSION, Cancellation, JobError,
                            _check_input_path, _load_table, _metrics, chronological_cut)

CONFIRMATIONS = ("target", "task", "time", "groups", "validation")
VALIDATIONS = {(False, False): "random", (True, False): "chronological", (False, True): "group",
               (True, True): "chronological_group"}  # (time column, group column)
MODELS = ("baseline", "linear", "random_forest", "gradient_boosting")
PRIMARY = {"classification": ("balanced_accuracy", True), "regression": ("mae", False)}  # name, higher is better
MIN_TRAIN, MIN_TEST = 20, 10
MISSING = "(missing)"
KEYS = {"manifest_version": int, "kind": str, "job_id": str, "data_path": str, "task": str, "inputs": list,
        "confirmed": list, "validation": str, "folds": int, "seed": int, "result_path": str, "cancel_file": str}


def validate_manifest(m: dict) -> None:
    def bad(message: str, kind: str = "invalid_manifest") -> JobError:
        return JobError(EXIT_BAD_INPUT, kind, message)

    if unknown := sorted(set(m) - set(KEYS)):
        raise bad(f"unknown manifest keys {unknown}")
    for key, typ in KEYS.items():
        if key in m and (not isinstance(m[key], typ) or isinstance(m[key], bool)):
            raise bad(f"'{key}' has the wrong type")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise bad(f"manifest_version {m.get('manifest_version')} is not supported", "unsupported_version")
    for key in ("job_id", "data_path", "inputs"):
        if not m.get(key):
            raise bad(f"missing required key '{key}'")
    if missing := [c for c in CONFIRMATIONS if c not in m.get("confirmed", [])]:
        raise bad(f"not confirmed: {missing}", "not_confirmed")
    if m.get("task") not in PRIMARY:
        raise bad(f"unsupported task '{m.get('task')}'")
    if m.get("validation") not in VALIDATIONS.values():
        raise bad(f"unsupported validation '{m.get('validation')}'")
    if not 2 <= m.get("folds", 5) <= 10:
        raise bad("folds must be within [2, 10]")
    columns = []
    for i in m["inputs"]:
        if (not isinstance(i, dict) or set(i) != {"column", "type"} or not isinstance(i["column"], str)
                or not i["column"] or i["type"] not in ("number", "category")):
            raise bad("every input needs a column and a type (number or category)")
        columns.append(i["column"])
    if len(set(columns)) != len(columns):
        raise bad("an input is listed twice")
    if reserved := sorted({"y", "t", "g"} & set(columns)):
        raise JobError(EXIT_DATA, "leakage", f"the target, time or group column is listed as an input: {reserved}")


def make_folds(validation: str, y, t, g, n_folds: int, seed: int, classes: bool):
    """Yields (train rows, test rows). With time: the rows are cut into n_folds + 1 blocks at timestamp
    boundaries; fold i tests on block i + 1 and trains on the blocks before it. With groups as well, the
    groups are dealt to the folds, and the fold's groups are tested only, never trained on."""
    import numpy as np
    from sklearn.model_selection import GroupKFold, KFold, StratifiedGroupKFold, StratifiedKFold

    rows = np.arange(len(y))
    if g is not None:
        n_folds = min(n_folds, len(np.unique(g)))
        if n_folds < 2:
            raise JobError(EXIT_DATA, "invalid_split", "at least two groups are needed to test on new groups")
    if validation == "random":
        smallest = min(np.unique(y, return_counts=True)[1]) if classes else 0
        cv = (StratifiedKFold if classes and smallest >= n_folds else KFold)(n_folds, shuffle=True, random_state=seed)
        yield from cv.split(rows, y)
        return
    if validation == "group":
        # Stratifying needs every class often enough; otherwise only the groups decide.
        smallest = min(np.unique(y, return_counts=True)[1]) if classes else 0
        cv = StratifiedGroupKFold(n_folds) if classes and smallest >= n_folds else GroupKFold(n_folds)
        yield from cv.split(rows, y, g)
        return
    order = np.argsort(t, kind="stable")
    times = t[order]
    cuts = [0]
    for i in range(1, n_folds + 1):
        try:
            cut = chronological_cut(times, len(times) - round(len(times) * i / (n_folds + 1)))
        except JobError:
            continue  # everything before this cut is one single timestamp
        if cut > cuts[-1]:
            cuts.append(cut)
    cuts.append(len(times))
    held_out = np.full(len(y), -1)
    if g is not None:
        for fold, (_, test) in enumerate(GroupKFold(n_folds).split(rows, groups=g)):
            held_out[test] = fold
    for i in range(1, len(cuts) - 1):
        train, test = order[:cuts[i]], order[cuts[i]:cuts[i + 1]]
        if g is not None:
            train, test = train[held_out[train] != i - 1], test[held_out[test] == i - 1]
        yield train, test


def make_model(name: str, task: str, kinds: list[str], seed: int):
    """One pipeline per model: everything that is learned from values is fitted with it."""
    from sklearn.compose import ColumnTransformer
    from sklearn.dummy import DummyClassifier, DummyRegressor
    from sklearn.ensemble import (HistGradientBoostingClassifier, HistGradientBoostingRegressor,
                                  RandomForestClassifier, RandomForestRegressor)
    from sklearn.impute import SimpleImputer
    from sklearn.linear_model import LogisticRegression, Ridge
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import OneHotEncoder, StandardScaler
    from sklearn.tree import DecisionTreeClassifier, DecisionTreeRegressor

    cls = task == "classification"
    if name == "baseline":
        return DummyClassifier(strategy="most_frequent") if cls else DummyRegressor()
    numbers = [SimpleImputer(strategy="median", keep_empty_features=True)]
    if name == "linear":
        numbers.append(StandardScaler())
    prepare = ColumnTransformer([
        ("number", make_pipeline(*numbers), [i for i, k in enumerate(kinds) if k == "number"]),
        ("category", OneHotEncoder(handle_unknown="infrequent_if_exist", max_categories=20, sparse_output=False),
         [i for i, k in enumerate(kinds) if k == "category"])])
    # All classes count the same, as in balanced accuracy. No early stopping: it would set aside random rows.
    if name == "linear":
        model = LogisticRegression(max_iter=1000, class_weight="balanced") if cls else Ridge()
    elif name == "random_forest":
        model = (RandomForestClassifier(n_estimators=50, min_samples_leaf=5, class_weight="balanced", n_jobs=1,
                                        random_state=seed) if cls else
                 RandomForestRegressor(n_estimators=50, min_samples_leaf=5, max_features=1 / 3, n_jobs=1,
                                       random_state=seed))
    elif name == "gradient_boosting":
        model = (HistGradientBoostingClassifier(early_stopping=False, class_weight="balanced", random_state=seed)
                 if cls else HistGradientBoostingRegressor(early_stopping=False, random_state=seed))
    else:  # "single": a small tree on one input, for the leakage audit
        model = (DecisionTreeClassifier(max_depth=4, min_samples_leaf=5, class_weight="balanced", random_state=seed)
                 if cls else DecisionTreeRegressor(max_depth=4, min_samples_leaf=5, random_state=seed))
    return make_pipeline(prepare, model)


def _row_ids(columns: list):
    """The same number for rows with the same values."""
    import numpy as np

    ids = np.zeros(len(columns[0]), dtype=np.int64)
    for c in columns:
        codes = np.unique(c, return_inverse=True)[1]
        ids = np.unique(ids * (int(codes.max()) + 1) + codes, return_inverse=True)[1]
    return ids


def run_compare(m: dict, cancel: Cancellation) -> dict:
    import numpy as np
    import pyarrow as pa

    t0 = time.perf_counter()
    path, fmt = _check_input_path(m)
    cancel.checkpoint("load")
    cancel.stage_delay("load")
    table = _load_table(path, fmt)
    load_ms = (time.perf_counter() - t0) * 1000
    cancel.checkpoint("prepare")
    task, seed, validation = m["task"], m.get("seed", 42), m["validation"]
    classes = task == "classification"
    names = [i["column"] for i in m["inputs"]]
    kinds = [i["type"] for i in m["inputs"]]
    have = table.column_names
    for c in ["y", *names]:
        if c not in have:
            raise JobError(EXIT_DATA, "unknown_column", f"column '{c}' not in data (have {have})")
    expected = VALIDATIONS["t" in have, "g" in have]
    if validation != expected:
        raise JobError(EXIT_DATA, "invalid_split",
                       f"validation '{validation}' does not fit the data: it must be '{expected}'")
    for c in ("y", "t", "g"):
        if c in have and table.column(c).null_count:
            raise JobError(EXIT_DATA, "missing_values", f"column '{c}' contains NULLs")
    if table.num_rows < MIN_TRAIN + MIN_TEST:
        raise JobError(EXIT_DATA, "invalid_split",
                       f"only {table.num_rows} usable rows; at least {MIN_TRAIN + MIN_TEST} are needed")

    def number(c: str) -> bool:
        kind = table.schema.field(c).type
        return pa.types.is_floating(kind) or pa.types.is_integer(kind)

    def floats(c: str):
        return np.array(table.column(c).to_numpy(zero_copy_only=False), dtype=float)

    def texts(c: str):
        return np.array([MISSING if s is None else s for s in table.column(c).cast(pa.string()).to_pylist()], dtype=object)

    if classes:
        y = texts("y")
    else:
        if not number("y"):
            raise JobError(EXIT_DATA, "invalid_target", "a regression target must be a number")
        y = floats("y")
        if not np.isfinite(y).all():
            raise JobError(EXIT_DATA, "missing_values", "the target contains NaN or infinite values")
    t = np.array(table.column("t").to_numpy(zero_copy_only=False), dtype=np.int64) if "t" in have else None
    g = np.unique(texts("g"), return_inverse=True)[1] if "g" in have else None

    x = np.empty((len(y), len(names)), dtype=object)
    y_codes = np.unique(y, return_inverse=True)[1]
    parts = [y_codes]  # what makes two rows the same
    for j, (c, kind) in enumerate(zip(names, kinds)):
        if kind == "number":
            if not number(c):
                raise JobError(EXIT_DATA, "no_features", f"input '{c}' is not a number")
            v = floats(c)
            v[~np.isfinite(v)] = np.nan
            parts += [np.isnan(v), np.nan_to_num(v)]
            same = np.array_equal(v, y_codes if classes else y)
        else:
            v = texts(c)
            parts.append(v)
            same = classes and np.array_equal(v, y)
        if same:
            raise JobError(EXIT_DATA, "leakage", f"input '{c}' is identical to the target")
        x[:, j] = v
    ids = _row_ids(parts)

    folds, skipped, splits = [], [], []
    for n, (train, test) in enumerate(make_folds(validation, y, t, g, m.get("folds", 5), seed, classes), start=1):
        reason = ("too few rows" if len(train) < MIN_TRAIN or len(test) < MIN_TEST
                  else "only one class in the training rows" if classes and len(np.unique(y[train])) < 2 else "")
        if reason:
            skipped.append({"fold": n, "reason": reason, "train_rows": len(train), "test_rows": len(test)})
            continue
        # Measured on the rows that are really used, not assumed from the way they were split.
        fold = {"fold": n, "train_rows": len(train), "test_rows": len(test),
                "shared_rows": len(np.intersect1d(train, test)),
                "repeated_rows": int(np.isin(ids[test], ids[train]).sum()),
                "unseen_class_rows": int((~np.isin(y_codes[test], y_codes[train])).sum()) if classes else 0}
        if t is not None:
            # Microseconds as text: they may not fit into a JSON number.
            fold.update({"train_until": str(t[train].max()), "test_from": str(t[test].min()),
                         "test_until": str(t[test].max()),
                         "train_rows_not_before_test": int((t[train] >= t[test].min()).sum())})
        if g is not None:
            fold.update({"train_groups": len(np.unique(g[train])), "test_groups": len(np.unique(g[test])),
                         "shared_groups": len(np.intersect1d(g[train], g[test]))})
        if fold["shared_rows"] or fold.get("train_rows_not_before_test") or fold.get("shared_groups"):
            raise JobError(EXIT_DATA, "leakage", f"fold {n} mixes training and test rows: {fold}")
        folds.append(fold)
        splits.append((train, test))
    if len(splits) < 2:
        why = "; ".join(f"fold {s['fold']}: {s['reason']}" for s in skipped) or "too few different times"
        raise JobError(EXIT_DATA, "invalid_split", f"fewer than two folds can be tested ({why})")

    spent = {"fit": 0.0, "predict": 0.0}
    # Two classes: the test scores also get roc_auc from the predicted probability of the second class
    # (sorted order), e.g. adversarial validation of two datasets (drift).
    levels = np.unique(y) if classes else []
    positive = levels[1] if len(levels) == 2 else None

    def fit_predict(name: str, columns: list[int], train, test):
        cancel.checkpoint("fit")
        model = make_model(name, task, [kinds[j] for j in columns], seed)
        x_train, x_test = x[np.ix_(train, columns)], x[np.ix_(test, columns)]
        cancel.stage_delay("fit", interruptible=False)
        try:
            t1 = time.perf_counter()
            model.fit(x_train, y[train])
            t2 = time.perf_counter()
            out = model.predict(x_train), model.predict(x_test)
            prob = None
            if positive is not None and hasattr(model, "predict_proba"):
                prob = model.predict_proba(x_test)[:, list(model.classes_).index(positive)]
            t3 = time.perf_counter()
        except MemoryError:
            raise
        except Exception as exc:  # noqa: BLE001
            raise JobError(EXIT_TRAIN, "training_failed", f"{name}: {type(exc).__name__}: {exc}") from exc
        spent["fit"] += (t2 - t1) * 1000
        spent["predict"] += (t3 - t2) * 1000
        return out[0], out[1], prob

    def score(y_true, y_pred, prob=None) -> dict:
        s = _metrics(task, y_true, y_pred)
        if prob is not None and len(np.unique(y_true)) == 2:
            from sklearn.metrics import roc_auc_score
            s["roc_auc"] = float(roc_auc_score(y_true == positive, prob))
        if not all(np.isfinite(v) for v in s.values()):
            raise JobError(EXIT_TRAIN, "training_failed", "the scores are not finite (values too large)")
        return s

    models = []
    for name in MODELS:
        entry = {"name": name, "test": [], "train": []}  # one set of scores per fold
        for train, test in splits:
            p_train, p_test, prob = fit_predict(name, list(range(len(names))), train, test)
            entry["test"].append(score(y[test], p_test, prob))
            entry["train"].append(score(y[train], p_train))
        models.append(entry)
    # One input alone should not predict the target almost perfectly (last fold: usually the most training rows).
    train, test = splits[-1]
    alone = "balanced_accuracy" if classes else "r2"
    single = []
    for j, c in enumerate(names):
        s = score(y[test], *fit_predict("single", [j], train, test)[1:])
        single.append({"column": c, "score": s[alone], **({"roc_auc": s["roc_auc"]} if "roc_auc" in s else {})})
    metric, higher = PRIMARY[task]
    return {
        "status": "ok",
        "comparison": {
            "task": task, "rows": len(y), "inputs": names, "confirmed": list(CONFIRMATIONS), "seed": seed,
            "preprocessing_fit_on": "train", "validation": validation, "metric": metric, "higher_is_better": higher,
            "folds": folds, "skipped": skipped, "models": models,
            "single_input_metric": alone, "single_inputs": single,
        },
        "timings_ms": {"load": round(load_ms, 1), "fit": round(spent["fit"], 1), "predict": round(spent["predict"], 1),
                       "total": round((time.perf_counter() - t0) * 1000, 1)},
    }
