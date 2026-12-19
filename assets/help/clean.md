# Clean and prepare data

## Clean a column
Data > Clean a column… changes one column and makes a new dataset version; the original stays as it was. It can treat codes such as -999 or n/a as missing, convert units, flag outliers (nothing is removed) and fix different spellings of the same category. The numbers of what will change are shown before you apply it.

## Text health
Discover > Text health (and the banner at the top of Quality for a text, document or log dataset) gives a text column a score out of 100 and one card per problem: empty or very short texts, exact and near-duplicate texts (the same letters, other case, numbers or punctuation), encoding problems (Ã©, â€™, �), mixed scripts or languages, personal data (emails, phone numbers, card-like numbers, IBANs), repeated boilerplate lines, extreme lengths, extra or invisible spaces, inconsistent capitals, units written several ways and, with a label column, imbalanced and doubtful labels; for logs, lines without a time or level and message patterns seen once; for documents, chunks too short or too long and pages with no text. Each card says why it matters, shows up to 3 examples and has a Fix: drop empty texts, keep the first of each duplicate, repair the characters, mask personal data, strip the boilerplate lines or normalise the text. A fix is a Clean step: a new dataset version, the source never changes. The score is 100 × the product of (1 − weight × √share) over the cards. Improve with Assistant (Local or Cloud, as Settings > AI says) plans the fixes and a model from the cards' numbers (no texts), writes a pattern rule that opens in Text > Extract a pattern with a preview, labels groups of similar texts or extracts fields from 10 examples; nothing runs until you click.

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
