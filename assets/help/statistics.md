# Statistical tests

## Describe the columns
Open Stats and click Describe: count, mean, spread and quartiles of every numeric column, optionally per group of a category column.

## Choose and run a test
Choose the column and what to compare it with (nothing, another column or groups). The app suggests the tests that fit, the recommended one first, for example Welch's t-test for two groups, Welch's ANOVA for three or more, the chi-square test for two category columns or a correlation for two numeric columns. Click Run test.

## Read the result
The result card shows the statistic, the p-value, the effect size in plain words and the checks of the test's assumptions (independent rows, roughly normal, similar variances). A small p-value with a tiny effect usually means a difference that does not matter in practice.

## Rows that follow each other in time
Rows measured one after another (sensor data every few minutes) are not independent, so p-values are too small. The result says so and suggests repeating the test on hourly means.

## Save the results
Every result is kept in the list below the card. Export CSV… saves the list for Excel.
