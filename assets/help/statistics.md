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

## Find groups of rows (clusters)
Discover > Clusters… finds groups of rows that are alike in the chosen number columns and adds a cluster column in a new dataset version. k-means and the Gaussian mixture run in the app and propose k from the silhouette or BIC. With the AI pack: HDBSCAN (finds its own number of groups), agglomerative (Ward, takes k) and DBSCAN. DBSCAN shows the curve of each row's distance to its k-th nearest row (k = neighbours of a core row − 1, by default 2 × the number of columns − 1) and proposes the radius ε where the curve bends; rows beyond the bend are far from their neighbours and become "noise". It fits at most 50,000 rows; the others join the cluster of the nearest core row within ε, else they are noise. ε and the neighbours are stored in the step, so a replay finds the same groups. With a split column, fit on the train split only (on by default) so a model may use the clusters.
