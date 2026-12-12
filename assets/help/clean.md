# Clean and prepare data

## Clean a column
Data > Clean a column… changes one column and makes a new dataset version; the original stays as it was. It can treat codes such as -999 or n/a as missing, convert units, flag outliers (nothing is removed) and fix different spellings of the same category. The numbers of what will change are shown before you apply it.

## Go back to an earlier version
Every change makes a new version of the dataset; the earlier version stays in the dataset list, so you can select it again. Steps (status bar) lists what was done in this session.

## Time windows
Data > Make time windows… turns rows into windows of a fixed number of rows (for example 6 ten-minute rows = 1 hour), per group or entity such as a machine, with one row per window for the chosen signals.

## Validation rules
Data > Validation rules… sets the rules a dataset must meet per column: no missing values, no repeated values, a minimum and maximum, or the allowed values. The result shows which rules fail and on how many rows.

## Split for modelling
Data > Train/validation/test split… adds a column that says which rows are for training, validation and testing: at random, at random keeping the share of every class, by time (the oldest rows train, the newest test) or by group (every group in one split only). The same seed gives the same split every time.

## Repeat the steps in Python
File > Export recipe as code… writes a Python script and a notebook that repeat all steps of the current dataset.
