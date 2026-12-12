#include "core/DllSearch.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace eda {

bool restrictDllSearch() {
#ifdef _WIN32
    const bool defaults = SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) != FALSE;
    // Removes the current folder from the old search order as well; child processes inherit this.
    return SetDllDirectoryW(L"") != FALSE && defaults;
#else
    return true;
#endif
}

}  // namespace eda
