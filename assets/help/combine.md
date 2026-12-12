# Merge and combine datasets

## Merge two files by a key (join)
Import both files, then use Data > Join datasets…. Choose the other dataset and the key columns that match (for example customer_id in both). Keep decides which rows stay: all rows of the first dataset (left join), only rows that match (inner join), all rows of the second (right join) or all rows of both (full join). The dialog counts the result before you join and warns when a key matches several rows on both sides.

## Merge by nearest time (as-of)
In Data > Join datasets…, Match by "Nearest time (as-of)" takes, for every row, the last row of the other dataset at or before its time (or the first at or after), optionally only within a time limit and within the same group, for example the same machine.

## Stack files under each other
Files with the same columns (one per month or per site) are combined with File > Import data > Several files as one dataset… or Folder as one dataset….

## Compare two datasets or versions
Data > Compare datasets… compares a reference (before) with another dataset, version or slice (after): for every column, how its distribution and its missing values changed, with a test and a verdict. See Compare datasets and find drift.
