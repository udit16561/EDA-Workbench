#pragma once

// DLLs are loaded only from the app's folder, System32 and folders added on purpose, never from the
// current folder or PATH: otherwise a DLL placed next to a downloaded data file could run inside the app.
// Call first in main(). It covers DLLs loaded while the app runs; the DLLs Windows loads before main()
// are covered by /DEPENDENTLOADFLAG (src/app/CMakeLists.txt). Programs the app starts also no longer
// look for their DLLs in their current folder.

namespace eda {

// False when Windows refuses (then the old search order is still in use).
bool restrictDllSearch();

}  // namespace eda
