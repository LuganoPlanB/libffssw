cmake_minimum_required(VERSION 3.25)
project(libwinsearch VERSION 0.1.0 LANGUAGES C CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "libwinsearch requires Windows x64 and MSVC")
endif()

add_library(winsearch_build_probe OBJECT src/build_probe.cpp)
target_compile_features(winsearch_build_probe PRIVATE cxx_std_23)
set_target_properties(winsearch_build_probe PROPERTIES CXX_EXTENSIONS OFF)

add_library(winsearch SHARED src/abi.cpp $<TARGET_OBJECTS:winsearch_build_probe>)
target_compile_features(winsearch PRIVATE cxx_std_23)
set_target_properties(winsearch PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(winsearch PRIVATE WINSEARCH_BUILDING_DLL)
target_include_directories(winsearch PUBLIC include)

include(CTest)
if(BUILD_TESTING)
    add_executable(build_smoke tests/build_smoke.cpp $<TARGET_OBJECTS:winsearch_build_probe>)
    target_include_directories(build_smoke PRIVATE src)
    target_link_libraries(build_smoke PRIVATE winsearch)
    add_test(NAME build_smoke COMMAND build_smoke)

    add_executable(abi_smoke tests/abi_smoke.c tests/abi_smoke_cpp.cpp)
    target_link_libraries(abi_smoke PRIVATE winsearch)
    add_test(NAME abi_smoke COMMAND abi_smoke)
endif()
