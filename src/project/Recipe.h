#pragma once

// Recipe model v1 (UPGRADE_PLAN §5.1, Phase 1): recipe.json inside a .edaproj folder.
//
// Step contract: {id, op, params, inputs, output, created, author, enabled}.
//  * `op` comes from the op registry (opSpec); `params` are typed and checked against it.
//  * `inputs` are source ids ("src_…", from the source registry) or dataset ids ("ds_…")
//    produced by an earlier step.
//  * `output` is content-addressed: "ds_" + the first 16 bytes (hex) of
//    SHA-256(canonical JSON of {op, engine_version, params, inputs}). Identical steps give
//    identical ids, so a materialized snapshot can be reused; any change in op, params,
//    inputs or engine version gives a new id.
// Source files are never changed; every transformation is a new step (CLAUDE.md).

#include <QJsonObject>
#include <QJsonValue>

#include <filesystem>
#include <string>
#include <vector>

#include "core/Status.h"

namespace eda::project {

inline constexpr int kRecipeSchemaVersion = 1;

struct ParamSpec {
    std::string name;
    QJsonValue::Type type = QJsonValue::String;
    bool required = true;
};

struct OpSpec {
    std::string name;
    int engineVersion = 1;  // bump when the op's output for the same inputs/params changes
    std::vector<ParamSpec> params;  // params not listed here are rejected
    int minInputs = 1;
    int maxInputs = 1;
    bool sourceInputsOnly = false;  // import steps read registered sources, not datasets
};

// nullptr if `op` is not registered.
const OpSpec* opSpec(const std::string& op);
std::vector<std::string> registeredOps();

struct RecipeStep {
    std::string id;       // "step_<n>", unique in the recipe
    std::string op;
    QJsonObject params;
    std::vector<std::string> inputs;
    std::string output;   // content-addressed dataset id
    std::string created;  // ISO-8601 UTC
    std::string author;
    bool enabled = true;
};

struct Recipe {
    int schemaVersion = kRecipeSchemaVersion;
    std::vector<RecipeStep> steps;
};

// The content-addressed output id for a step; throws nothing, ignores id/created/author/enabled.
std::string outputIdFor(const std::string& op, const QJsonObject& params, const std::vector<std::string>& inputs);

// Checks one step against the registry and the steps before it in `recipe`
// (only steps [0, upTo) are visible to it).
Status validateStep(const Recipe& recipe, std::size_t upTo, const RecipeStep& step);

// Validates the whole recipe: registry, params, inputs, unique ids, output ids,
// and that no enabled step depends on a disabled one.
Status validateRecipe(const Recipe& recipe);

// Builds a step (id, output, created filled in), validates it and appends it.
Result<RecipeStep> appendStep(Recipe& recipe, const std::string& op, const QJsonObject& params,
                              const std::vector<std::string>& inputs, const std::string& author);

// recipe.json in the project folder; save is atomic and refuses an invalid recipe.
Result<Recipe> loadRecipe(const std::filesystem::path& projectDir);
Result<Recipe> loadRecipeFile(const std::filesystem::path& file);  // the same, from any file
Status saveRecipe(const std::filesystem::path& projectDir, const Recipe& recipe);

}  // namespace eda::project
