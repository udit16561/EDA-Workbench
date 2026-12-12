# Assistant

## What it does
The Assistant explains results in plain language: an audit finding, a statistics result, the model advisor's choice, a pipeline step and why a model was chosen. It can summarise the audit and say what to do next, in the order the audit ranked the findings. It answers Help questions from these pages.

## It runs on your PC
The Assistant is a local model (Qwen3-4B on llama.cpp). Nothing you see or ask leaves your PC. It reads only the facts the app computed (counts, scores, findings), never your rows. Ask also sees the names and types of the dataset's columns and the 3 most frequent values of each, never the rows themselves.

## Ask a question (beta)
Click Ask Assistant in the header (or press Ctrl+K) and type a question about the current dataset. The Assistant writes one SQL query that may only read this dataset; the result is shown with the query and the columns it reads, and Chart this draws it in Explore. Questions and answers are kept with the project. Check the SQL before you rely on the answer: in tests it was right for 22 of 25 questions.

## Make a chart from a sentence
Type what you want to see, for example "average price per category as a pie", and click Make chart. The Assistant picks the chart and its columns from the dataset; the chart opens in Explore with "Assistant made:" and what it drew, and you can change the columns in the chart.

## Explain a chart
Every chart has Explain in its header and in its right-click menu. The Assistant reads the values the chart draws, never the rows, and says what the chart shows; What should I check next? proposes up to three checks. Help > Take the tour shows the Assistant's places again.

## Every number is checked
Each sentence cites where its numbers come from, shown as "From the audit" or "From the card". An answer with a number or name that is not in those facts is written again once; if it is still wrong, it is not shown. Answers that contain personal data are never shown.

## Install it
Help > Install Assistant… downloads it (about 2.5 GB) once; restart the app afterwards. It is recommended for PCs with 16 GB of memory. Without it, the Explain buttons show a lock with the reason.
