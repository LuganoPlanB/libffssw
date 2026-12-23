cmake_minimum_required(VERSION 3.25)

include("${CMAKE_CURRENT_LIST_DIR}/abi/floor_sdk.cmake")
verify_floor_sdk("${floor_zip}")

function(run)
    execute_process(COMMAND ${ARGV} WORKING_DIRECTORY "${work}" RESULT_VARIABLE result
        OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "${ARGV} exited ${result}\n${output}\n${error}")
    endif()
endfunction()

string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef nonce)
set(work "${TEST_ROOT}/libffssw-abi-${CONFIG}-${nonce}")
if(EXISTS "${work}")
    message(FATAL_ERROR "Private ABI test directory already exists")
endif()
file(MAKE_DIRECTORY "${work}/fixture/nested" "${work}/candidate" "${work}/missing")
file(WRITE "${work}/fixture/nested/needle.txt" "fixture")
file(ARCHIVE_EXTRACT INPUT "${floor_zip}" DESTINATION "${work}/sdk")

set(generator_options)
if(GENERATOR_INSTANCE)
    list(APPEND generator_options "-DCMAKE_GENERATOR_INSTANCE=${GENERATOR_INSTANCE}")
endif()
if(GENERATOR_TOOLSET)
    list(APPEND generator_options "-T${GENERATOR_TOOLSET}")
endif()
run("${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}/abi" -B "${work}/build" -G "${GENERATOR}"
    -A "${PLATFORM}" "-DSDK=${work}/sdk" ${generator_options})
run("${CMAKE_COMMAND}" --build "${work}/build" --config "${CONFIG}")

file(COPY_FILE "${work}/build/${CONFIG}/abi_client.exe" "${work}/candidate/abi_client.exe")
file(COPY_FILE "${work}/build/${CONFIG}/abi_client.exe" "${work}/missing/abi_client.exe")
file(COPY_FILE "${CANDIDATE}" "${work}/candidate/ffssw.dll")
file(COPY_FILE "${work}/build/${CONFIG}/ffssw.dll" "${work}/missing/ffssw.dll")
run("${work}/candidate/abi_client.exe" "${work}/candidate/ffssw.dll" "${work}/fixture")
message(STATUS "v0.2.1 C client safely rejected the ABI 2 candidate DLL")

execute_process(COMMAND "${work}/missing/abi_client.exe" "${work}/missing/ffssw.dll" "${work}/fixture"
    WORKING_DIRECTORY "${work}" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result STREQUAL "2" OR NOT error MATCHES "^Missing ABI export: ffssw_checkpoint")
    message(FATAL_ERROR "Missing-export control exited ${result}\n${output}\n${error}")
endif()
message(STATUS "Incompatible DLL control exited ${result}: ${error}")
file(REMOVE_RECURSE "${work}")
