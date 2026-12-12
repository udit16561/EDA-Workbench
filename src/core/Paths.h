#pragma once

#include <filesystem>
#include <string>

#include "core/Status.h"

namespace eda {

// Windows opens paths of 260 or more characters only when its long-path setting is on. Otherwise such a
// file looks as if it did not exist. (The \\?\ prefix is no way out: DuckDB reads '?' as a wildcard.)
bool longPathsEnabled();

// Ok, or InvalidArgument with what to do. `extra` = characters that will be added to a folder's path.
Status checkPathLength(const std::filesystem::path& path, std::size_t extra = 0, bool longPaths = longPathsEnabled());

}  // namespace eda
