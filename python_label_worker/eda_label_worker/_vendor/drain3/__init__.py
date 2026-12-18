# Drain3 0.9.11 (MIT, LICENSE.txt; sdist SHA-256 9ab4b1407fad74f56554ae371ef019c3c7985861631f4bab46a0e92585125f75):
# drain.py and simple_profiler.py unmodified (masking.py and the persistence modules are not used). This file replaces the package's __init__, which
# imports TemplateMiner (persistence through jsonpickle, not used here). eda_label_worker/logs.py puts
# the _vendor folder on sys.path so the modules' own `from drain3.… import` lines resolve.
