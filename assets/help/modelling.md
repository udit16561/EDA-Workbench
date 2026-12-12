# Model advisor and pipelines

## Model advisor
Data > Model advisor… walks you through five confirmations: the target to predict, the kind of task, whether time matters, whether rows belong to groups, and how the model will be tested. It then checks the inputs for leaks and problems and compares simple models with a baseline, always tested on later rows or on new groups when time or groups matter.

## Build a pipeline
Model > Build pipeline… (or Build a pipeline… on the audit) makes a pipeline card from the confirmed plan and the latest audit: every step with its reason and the findings it answers, the models to compare, the validation and the metric. Quick runs in about 5 minutes on at most 20,000 rows; Thorough uses more folds and tunes settings inside the folds.

## Read the result
The chosen model is the simplest one within one standard error of the best. Its score on held-out rows, never used to fit or choose it, is shown next to the baseline's.

## Export the pipeline as code
Export as code… writes a Python script and a notebook that rerun the pipeline and check that they get the same scores.

## What it needs
Comparing models and running pipelines need the AI pack (the Python worker). Without it, the card can still be read and exported.
