# Data audit and data checks

## Run the data audit
Open Overview and click Run full audit. The audit checks structure, completeness, validity, consistency, distributions, relationships, the target, time series, text, personal data and drift in one background job. Findings appear as they are found.

## The data health score
The score is 100 minus a penalty per open finding: a critical finding costs up to 15 points and a warning up to 5, scaled by the share of rows it affects and its confidence; information costs nothing. Hover over the score for the exact rule.

## Work with a finding
Each finding shows its numbers and how they were computed. Show rows opens the affected rows in the grid. Apply makes a new version of the dataset with the fix (for example make placeholder values missing, flag rows or mask a column); the current version stays. Dismiss hides a finding you accept; Show dismissed brings it back.

## Data checks and suggestions
Suggestions > Check data of the current dataset runs the quick data checks (missing values, duplicates, placeholder values, stuck sensors and more). The Quality stage lists them with the same Show rows, Apply and Dismiss buttons.

## Personal data
The audit looks for e-mail addresses, phone numbers, ID and card numbers and name columns. Mask such columns (Apply on the finding) before exporting data, sharing a report or asking the Assistant about them. The app warns before a report or export when personal data was found.

## Big files: quick answers, approximate results and Run exact
On a big table the audit and the data checks can take minutes. Before such a job the app shows its estimate for this PC and offers a quick answer from a random sample (marked ≈ and never saved as the result), running it in the background (pause, resume and cancel it in the Jobs panel, which shows the time left), working on a smaller sample (a new dataset version) or converting a CSV to Parquet first. The data checks run on a sample automatically when all rows would take more than 30 seconds; their header then says "≈ from a random sample of N rows", and Run checks counts all rows. A number marked ≈ says in its tooltip how it was made and its error at 95%. To count distinct values exactly, right-click a column header and choose Count distinct values exactly. Settings > Low-spec mode sizes the app for a 4-core, 8 GB PC from the next start.
