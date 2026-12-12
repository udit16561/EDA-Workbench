# v1.1d: the real app runs a recipe without a window (--run). The same data in another folder and
# with another number of threads gives the same checksums; wrong options end with an exit code;
# saved validation rules are checked (exit code 4 when one fails, v1.1 C4).
#   cmake -DEXE=<path> -DDIR=<scratch folder> -P check_app_run.cmake
file(REMOVE_RECURSE "${DIR}")
file(MAKE_DIRECTORY "${DIR}")
function(app expected)
    execute_process(COMMAND "${EXE}" --workspace "${DIR}/workspace" ${ARGN}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    if(NOT rc EQUAL expected)
        message(FATAL_ERROR "exit code ${rc}, expected ${expected}: ${ARGN}\n${out}\n${err}")
    endif()
endfunction()
app(0 --write-samples "${DIR}/samples")
app(0 --make-sample-project "${DIR}/p.edaproj" --sample-csv "${DIR}/samples/sample_sensors.csv")
app(0 --run "${DIR}/p.edaproj" --out "${DIR}/a" --threads 1)
app(0 --run "${DIR}/p.edaproj/recipe.json" --input "${DIR}/samples" --out "${DIR}/b" --threads 4)
foreach(run a b)
    file(READ "${DIR}/${run}/run.json" json)
    string(JSON status_${run} GET "${json}" status)
    string(JSON sum_${run} GET "${json}" checksum)
    string(JSON file_${run} GET "${json}" datasets 0 file)
    if(NOT status_${run} STREQUAL "ok" OR NOT EXISTS "${DIR}/${run}/${file_${run}}")
        message(FATAL_ERROR "run ${run} is incomplete:\n${json}")
    endif()
endforeach()
string(LENGTH "${sum_a}" length)
if(NOT length EQUAL 64 OR NOT sum_a STREQUAL sum_b)
    message(FATAL_ERROR "checksums differ: '${sum_a}' and '${sum_b}'")
endif()
app(1 --run "${DIR}/p.edaproj" --out "${DIR}/a")        # the folder is in use
app(2 --run "${DIR}/p.edaproj")                         # no --out
app(1 --run "${DIR}/p.edaproj" --no-such-option)        # reported by the option parser, without a message box
# v1.1 C4: validation rules saved in the project are checked; a failing rule ends with exit code 4
string(JSON name GET "${json}" datasets 0 name)
file(WRITE "${DIR}/p.edaproj/validation.json" "{\"schema_version\": 1, \"rule_sets\": [{\"dataset\": \"${name}\", \"columns\": []}]}")
app(0 --run "${DIR}/p.edaproj" --out "${DIR}/c")
file(READ "${DIR}/c/run.json" json_c)
string(JSON passed GET "${json_c}" validation 0 passed)
if(NOT passed)
    message(FATAL_ERROR "the validation did not pass:\n${json_c}")
endif()
file(WRITE "${DIR}/p.edaproj/validation.json"
     "{\"schema_version\": 1, \"rule_sets\": [{\"dataset\": \"${name}\", \"columns\": [{\"column\": \"no_such_column\", \"type\": \"DOUBLE\"}]}]}")
app(4 --run "${DIR}/p.edaproj" --out "${DIR}/d")
file(READ "${DIR}/d/run.json" json_d)
string(JSON check GET "${json_d}" validation 0 failures 0 check)
if(NOT check STREQUAL "column")
    message(FATAL_ERROR "the missing column was not reported:\n${json_d}")
endif()
message(STATUS "same checksum twice: ${sum_a}")
