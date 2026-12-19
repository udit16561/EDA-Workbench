#pragma once
// v1.2 U7: Discover through Ask Assistant. A sentence that asks for a Discover task ("cluster these
// machines into 4 groups", "find the unusual rows", "texts similar to 'late delivery'") is recognised
// by fixed rules, here and not by the model, so it works the same every time and needs no answer to
// check (QUESTIONS #103). The result names the tool and the choices read from the sentence (columns
// of the dataset it names, k, method, share, search text); the window opens that dialog or tab with
// the choices filled in and the user confirms. Any other sentence stays a question for Ask.

#include <string>
#include <vector>

#include "assistant/ChatBackend.h"
#include "core/Status.h"

namespace eda::assistant {

enum class DiscoverAction { None, Clusters, Anomalies, Map, TextPatterns, NearDuplicates, Search, Fields, LogTemplates };

struct DiscoverIntent {
    DiscoverAction action = DiscoverAction::None;
    std::vector<std::string> columns;  // columns of the dataset the sentence names, in dataset order
    int k = 0;                         // clusters: "into 4 groups", "k = 4" (2-20); 0 = let the dialog propose
    std::string method;                // kmeans, mixture, hdbscan, dbscan, agglomerative, robust_z, mahalanobis,
                                       // isolation_forest, lof, pca, umap, tsne; "" = the dialog's default
    double share = 0;                  // anomalies: "the top 2 %" (0.1-20); 0 = the dialog's default
    std::string query;                 // search: the quoted text, or the words after "similar to" / "like" / "about"
};

DiscoverIntent discoverIntent(const std::string& sentence, const std::vector<std::string>& datasetColumns);
// "Clusters (k-means, k = 4) on rpm, temperature" — what the suggestion card says it will open.
std::string describe(const DiscoverIntent& intent);

// v1.3 (QUESTIONS #103, owner: both): when the rules find no tool but the sentence has a Discover cue word
// ("group", "similar", "weird", "pattern"…), the model picks the tool through a JSON schema (tool,
// columns of the dataset, k, search text). The answer is checked here; anything that does not fit is
// None, and the sentence stays an Ask question. The user still confirms in the tool.
bool mayBeDiscover(const std::string& sentence);
Result<DiscoverIntent> modelDiscoverIntent(IChatBackend& backend, const std::string& sentence,
                                           const std::vector<std::string>& datasetColumns, const CancellationToken* token);
std::string discoverIntentSchema(const std::vector<std::string>& datasetColumns);
DiscoverIntent parseDiscoverIntent(const std::string& reply, const std::vector<std::string>& datasetColumns);

}  // namespace eda::assistant
