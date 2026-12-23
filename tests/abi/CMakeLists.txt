cmake_minimum_required(VERSION 3.25)
project(ffssw_released_client LANGUAGES C)

add_executable(abi_client client.c)
target_compile_features(abi_client PRIVATE c_std_11)
target_include_directories(abi_client PRIVATE "${SDK}/include")
target_link_libraries(abi_client PRIVATE "${SDK}/lib/ffssw.lib")

target_sources(abi_client PRIVATE floor.c)

# Give the loader every original export except one name. The client must
# reject this DLL before it calls any entry point.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/floor_exports.inc" declarations)
set(seen_names)
set(exports "EXPORTS\n")
foreach(decl IN LISTS declarations)
    if(decl MATCHES "^ABI_FUNCTION\\((ffssw_[a-z_]+)," AND
       NOT CMAKE_MATCH_1 STREQUAL "ffssw_checkpoint" AND
       NOT CMAKE_MATCH_1 IN_LIST seen_names)
        list(APPEND seen_names "${CMAKE_MATCH_1}")
        string(APPEND exports "    ${CMAKE_MATCH_1}=unexpected_call\n")
    endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/missing.def" "${exports}")
add_library(abi_missing SHARED missing.c "${CMAKE_CURRENT_BINARY_DIR}/missing.def")
set_target_properties(abi_missing PROPERTIES OUTPUT_NAME ffssw)
