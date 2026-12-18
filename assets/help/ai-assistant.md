# Assistant

## What it does
The Assistant explains results in plain language: an audit finding, a statistics result, the model advisor's choice, a pipeline step and why a model was chosen. It can summarise the audit and say what to do next, in the order the audit ranked the findings. It answers Help questions from these pages.

## Off, Local or Cloud
Off by default. Local: nothing leaves this PC. Cloud: only what the chosen level allows is sent, to the provider you chose, under your own account. Choose the mode in Settings > AI (the header button shows it, for example "Assistant · Cloud · Groq").

Local is a model on your PC (Qwen3-4B on llama.cpp). Cloud uses a provider you pick (Anthropic, OpenAI, Google Gemini, Groq, Cerebras, OpenRouter, Mistral or an OpenAI-compatible address) with your own API key; Settings > AI links to each provider's key page and notes its free limits and whether it may train on what you send. The key is kept in Windows Credential Manager, never in a project, a log, the report or an export.

## What the Assistant sees
It reads the facts the app computed (counts, scores, findings), never your rows. Ask also sees the names and types of the dataset's columns. The data-sharing chip in the Assistant panel sets what may go to a cloud model for this project: level 1 (default) column names, types and aggregates; level 2 adds the 3 most frequent values of each column; level 3 adds row text, and each feature asks you first. Sensitive columns you mark are never sent, and the first cloud request shows exactly what will be sent. Two features read text from rows, and only when you click them: Suggest names in the Text groups list (each group's keywords and its 3 most common texts) and Extract fields (Discover > Text > Fields; the text of each row it fills in, a preview of 50 texts, then at most the number of rows you choose, 5,000 by default). In Local mode that text stays on this PC; in Cloud mode they need level 3.

## Costs and the call log
Settings > AI > Costs and log lists every cloud call (time, feature, provider, model, size, estimated cost; never the content). The panel shows this session's calls and cost. Before a job of more than 20 calls the app shows the estimate, and at USD 1.00 in a session it stops and asks. If a cloud call fails (no key, a free limit reached, no network), the message says why (and points to Local when it is installed); the app never switches by itself.

## Ask a question (beta)
Click Ask Assistant in the header (or press Ctrl+K) and type a question about the current dataset. The Assistant writes one SQL query that may only read this dataset; the result is shown with the query and the columns it reads, and Chart this draws it in Explore. Questions and answers are kept with the project. Check the SQL before you rely on the answer: in tests it was right for 22 of 25 questions.

## Make a chart from a sentence
Type what you want to see, for example "average price per category as a pie", and click Make chart. The Assistant picks the chart and its columns from the dataset; the chart opens in Explore with "Assistant made:" and what it drew, and you can change the columns in the chart.

## Discover tasks in Ask
Ask can also open the Discover tools. Type, for example, "cluster these machines into 4 groups by speed and load", "find the unusual rows, the top 2 %", "a UMAP of the rows", "find near-duplicate tickets", "texts similar to 'late delivery'", "extract the fields order number and amount" or "group the log messages into templates". Instead of a query, the panel shows what it will open, with the choices it read from the sentence (the columns you named, the number of groups, the method, the share, the search text). Click Open the dialog… or Open in Discover, check the choices and confirm there; nothing runs before that. These sentences are recognised by fixed rules, not by the model.

## Explain a chart
Every chart has Explain in its header and in its right-click menu. The Assistant reads the values the chart draws, never the rows, and says what the chart shows; What should I check next? proposes up to three checks. Help > Take the tour shows the Assistant's places again.

## Every number is checked
Each sentence cites where its numbers come from, shown as "From the audit" or "From the card". An answer with a number or name that is not in those facts is written again once; if it is still wrong, it is not shown. Answers that contain personal data are never shown.

## Install it
Help > Install Assistant… downloads it (about 2.5 GB) once; restart the app afterwards. It is recommended for PCs with 16 GB of memory. Without it (and without Cloud mode), the Explain buttons show a lock with the reason.
