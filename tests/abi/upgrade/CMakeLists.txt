cmake_minimum_required(VERSION 3.25)
project(ffssw_abi_upgrade LANGUAGES C)

foreach(kind IN ITEMS reference candidate additive drift)
    add_executable(probe_${kind} "${CMAKE_CURRENT_BINARY_DIR}/layout.c")
    target_compile_features(probe_${kind} PRIVATE c_std_11)
    target_include_directories(probe_${kind} PRIVATE "${${kind}_include}")
endforeach()

add_library(additive SHARED ../missing.c "${CMAKE_CURRENT_BINARY_DIR}/additive.def")
