# The tools root (vcpkg, Qt, Qwt, llama.cpp, the local models): the environment variable EDA_TOOLS_ROOT,
# else the first folder named "tools" with a vcpkg folder in it, next to the source folder or in any
# folder above it. No path of a particular PC is written here.
function(eda_find_tools_root out)
    if(DEFINED ENV{EDA_TOOLS_ROOT})
        file(TO_CMAKE_PATH "$ENV{EDA_TOOLS_ROOT}" _root)
        set(${out} "${_root}" PARENT_SCOPE)
        return()
    endif()
    set(_dir "${PROJECT_SOURCE_DIR}")
    while(TRUE)
        if(EXISTS "${_dir}/tools/vcpkg")
            set(${out} "${_dir}/tools" PARENT_SCOPE)
            return()
        endif()
        get_filename_component(_up "${_dir}" DIRECTORY)
        if(_up STREQUAL _dir)
            break()
        endif()
        set(_dir "${_up}")
    endwhile()
    set(${out} "${PROJECT_SOURCE_DIR}/../tools" PARENT_SCOPE)  # not found: where the build guide puts it
endfunction()
