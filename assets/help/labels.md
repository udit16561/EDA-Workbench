# Texts and labels

## Group similar texts
Data > Group similar texts… puts texts with a similar meaning into groups (for example support tickets about invoices), names each group by its keywords and shows them on a map. It needs the AI pack. Each text also gets an outlier score (how unlike its nearest texts it is). From 4,096 distinct texts on, the score is approximate: it is read from the map's neighbour graph, which is much faster and ranks texts the same way in tests. Settings > Exact outlier score for text groups computes it exactly (slower). The group list and the report say which score was used. Method: HDBSCAN (recommended) finds groups of any density; DBSCAN uses one radius for all groups, set where the curve of distances to the nearest texts bends. Both call the texts that fit no group "noise"; the step records the method.

## Label rows with rules
Data > Label rows with rules… sets a label column with rules such as "the message contains invoice". The rules are a step and are replayed on new versions.

## Review labels
Data > Review labels… shows rows one by one with what the rules and the label check say about them, so you can confirm or correct the label.

## Check labels
Data > Check labels… finds rows whose label is probably wrong, from how similar texts are labelled. It needs the AI pack.
