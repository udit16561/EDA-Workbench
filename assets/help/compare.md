# Compare datasets and find drift

## Compare two datasets, versions or slices
Data > Compare datasets… compares a reference (before) with something to compare it with (after), column by column. Choose Two datasets or versions, for example last year's file and this year's, or an earlier version of a dataset and the current one. Or choose Two slices of one dataset: the rows before and from a time (choose a time column and the moment to split at), or the rows with one value of a column against the rows with another (for example machine M1 against M2). The slice column itself is left out of the comparison. Click Compare; the columns with the most drift come first.

## What the columns of the result mean
For every column the table shows the missing values before and after, a test of the change (Kolmogorov-Smirnov for numbers, chi-square for categories) with its p-value, the population stability index (PSI), the mean and median before and after, an effect size and a small chart of both distributions (outline: before, filled: after). With many rows even tiny differences get p < 0.05, so judge the change by the PSI and the effect size rather than by p.

## Verdicts
Each column gets a verdict, and the card under the table explains the selected column.
- Changed: the column is only in one of the two, or its type changed.
- Drift: PSI of 0.25 or more, the share of missing values moved by 10 points or more, or new categories hold 5 % or more of the rows after.
- Moderate: PSI from 0.1, the missing values moved by 2 points or more, any new or missing category, or a medium or large effect size.
- Stable: none of these.
The card names new categories (only after) and missing categories (only before) with their share of the rows. Columns with more than 100 different values, such as free text or identifiers, do not list them.

## Can a model tell them apart?
This button trains the models of the model advisor to tell the rows before from the rows after (at most 25,000 of each, the same sample every time; identifiers and the slice column are left out). The result is an AUC: 0.5 means a model cannot tell them apart, 1 means it can always tell. Below 0.6 the two look alike, from 0.75 they clearly differ. The columns that separate them most are named with the AUC of a small tree on each alone. It needs the AI pack; without it the button says why under itself.

## Explain, save and export
Explain asks the Assistant for a short summary of the comparison; every number in it is checked against the comparison and cited. Save in project keeps the comparison, the model test and the explanation for the report, where they get their own section. Export CSV… writes one row per column with its verdict; Export JSON… writes everything, including the model test and the explanation.
