#pragma once

// One window at a time may have a project open: a second one would overwrite the steps of the first.

#include <filesystem>
#include <memory>

#include "core/Status.h"

class QLockFile;

namespace eda::project {

class ProjectLock {
public:
    ~ProjectLock();  // releases the project
    // Fails with a message that says who has the project open. A lock left by a crash on this PC is taken
    // over. Without write permission in the folder there is no lock file (nothing can be saved there anyway).
    // Afterwards the temporary files of saves that were cut off (a crash, a power cut) are removed.
    static Result<std::unique_ptr<ProjectLock>> acquire(const std::filesystem::path& projectDir);
    bool isFor(const std::filesystem::path& projectDir) const;

private:
    ProjectLock();
    std::filesystem::path dir_;
    std::unique_ptr<QLockFile> file_;
};

}  // namespace eda::project
