cmake_minimum_required(VERSION 3.25)
project(libwinsearch VERSION 0.1.0 LANGUAGES C CXX)
include(GNUInstallDirs)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "libwinsearch requires Windows x64 and MSVC")
endif()

add_library(winsearch_build_probe OBJECT src/build_probe.cpp)
target_compile_features(winsearch_build_probe PRIVATE cxx_std_23)
set_target_properties(winsearch_build_probe PROPERTIES CXX_EXTENSIONS OFF)

add_library(winsearch SHARED src/abi.cpp src/windows/folder.cpp src/windows/ntfs/inventory.cpp $<TARGET_OBJECTS:winsearch_build_probe>)
add_library(winsearch_core STATIC src/core/catalog.cpp src/core/match.cpp)
target_compile_features(winsearch_core PUBLIC cxx_std_23)
target_include_directories(winsearch_core PUBLIC src)
set_target_properties(winsearch_core PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(winsearch PRIVATE winsearch_core)
add_library(winsearch_ntfs STATIC src/windows/ntfs/records.cpp src/windows/ntfs/volume.cpp src/windows/ntfs/journal.cpp src/windows/ntfs/publication.cpp)
target_include_directories(winsearch_ntfs PRIVATE include)
target_link_libraries(winsearch_ntfs PUBLIC winsearch_core)
target_link_libraries(winsearch PRIVATE winsearch_ntfs)
target_compile_features(winsearch PRIVATE cxx_std_23)
set_target_properties(winsearch PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(winsearch PRIVATE WINSEARCH_BUILDING_DLL)
target_include_directories(winsearch PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
# Do not embed an absolute build-machine PDB path in the distributed DLL.
target_link_options(winsearch PRIVATE /PDBALTPATH:winsearch.pdb)

add_executable(winsearch_find examples/find.c)
target_link_libraries(winsearch_find PRIVATE winsearch)

add_library(winsearch_corpus STATIC bench/corpus.cpp)
target_link_libraries(winsearch_corpus PUBLIC winsearch_core)
target_include_directories(winsearch_corpus PUBLIC bench)

add_executable(winsearch_bench bench/main.cpp src/abi.cpp src/windows/folder.cpp)
target_compile_definitions(winsearch_bench PRIVATE WINSEARCH_STATIC)
target_include_directories(winsearch_bench PRIVATE include)
target_link_libraries(winsearch_bench PRIVATE winsearch_corpus Psapi)

add_library(winsearch_cache STATIC src/cache/codec.cpp src/cache/file.cpp src/cache/restore.cpp)
target_link_libraries(winsearch_cache PUBLIC winsearch_ntfs PRIVATE Advapi32)
target_include_directories(winsearch_cache PRIVATE include)
target_sources(winsearch PRIVATE src/cache/api.cpp)
target_link_libraries(winsearch PRIVATE winsearch_cache)

include(CTest)
if(BUILD_TESTING)
    add_library(winsearch_trigram STATIC src/core/trigram.cpp)
    target_link_libraries(winsearch_trigram PUBLIC winsearch_core)
    add_executable(trigram_bench bench/trigram.cpp src/abi.cpp)
    target_compile_definitions(trigram_bench PRIVATE WINSEARCH_STATIC)
    target_include_directories(trigram_bench PRIVATE include)
    target_link_libraries(trigram_bench PRIVATE winsearch_trigram winsearch_corpus Psapi)
    add_executable(trigram_diff tests/trigram_diff.cpp)
    target_link_libraries(trigram_diff PRIVATE winsearch_trigram winsearch_corpus winsearch_reference)
    add_test(NAME trigram_diff COMMAND trigram_diff)
    set_tests_properties(trigram_diff PROPERTIES TIMEOUT 60)
    add_executable(trigram_fallback tests/trigram_fallback.cpp src/abi.cpp)
    target_compile_definitions(trigram_fallback PRIVATE WINSEARCH_STATIC)
    target_include_directories(trigram_fallback PRIVATE include)
    target_link_libraries(trigram_fallback PRIVATE winsearch_corpus winsearch_reference)
    add_test(NAME trigram_fallback COMMAND trigram_fallback)
    add_executable(simd_fallback tests/simd_fallback.cpp src/abi.cpp)
    target_compile_definitions(simd_fallback PRIVATE WINSEARCH_STATIC)
    target_include_directories(simd_fallback PRIVATE include)
    target_link_libraries(simd_fallback PRIVATE winsearch_corpus winsearch_reference)
    add_test(NAME simd_fallback COMMAND simd_fallback)
    add_executable(typing_trace tests/typing_trace.cpp src/abi.cpp)
    target_compile_definitions(typing_trace PRIVATE WINSEARCH_STATIC)
    target_include_directories(typing_trace PRIVATE include)
    target_link_libraries(typing_trace PRIVATE winsearch_corpus)
    add_test(NAME typing_trace COMMAND typing_trace)
    set_tests_properties(typing_trace PROPERTIES TIMEOUT 30)
    add_executable(parallel_policy tests/parallel_policy.cpp src/abi.cpp)
    target_compile_definitions(parallel_policy PRIVATE WINSEARCH_STATIC)
    target_include_directories(parallel_policy PRIVATE include)
    target_link_libraries(parallel_policy PRIVATE winsearch_corpus)
    add_test(NAME parallel_policy COMMAND parallel_policy)
    set_tests_properties(parallel_policy PROPERTIES TIMEOUT 30)
    add_executable(cache_restore tests/cache_restore.cpp src/cache/api.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(cache_restore PRIVATE WINSEARCH_STATIC)
    target_include_directories(cache_restore PRIVATE include tests)
    target_link_libraries(cache_restore PRIVATE winsearch_cache winsearch_corpus)
    add_test(NAME cache_restore COMMAND cache_restore)
    add_test(NAME cache_restore_live COMMAND cache_restore --live)
    set_tests_properties(cache_restore_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_executable(cache_write tests/cache_write.cpp)
    target_link_libraries(cache_write PRIVATE winsearch_cache)
    add_test(NAME cache_write COMMAND cache_write)
    add_executable(journal_live tests/journal_live.cpp src/abi.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(journal_live PRIVATE WINSEARCH_STATIC)
    target_include_directories(journal_live PRIVATE include tests)
    target_link_libraries(journal_live PRIVATE winsearch_ntfs)
    add_test(NAME journal_live COMMAND journal_live)
    add_test(NAME journal_live_ntfs COMMAND journal_live --live)
    set_tests_properties(journal_live journal_live_ntfs PROPERTIES TIMEOUT 120)
    set_tests_properties(journal_live_ntfs PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(journal_replay tests/journal_replay.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(journal_replay PRIVATE WINSEARCH_STATIC)
    target_include_directories(journal_replay PRIVATE include tests)
    target_link_libraries(journal_replay PRIVATE winsearch_ntfs)
    add_test(NAME journal_replay COMMAND journal_replay)
    set_tests_properties(journal_replay PROPERTIES TIMEOUT 30)
    add_test(NAME journal_replay_live COMMAND journal_replay --live)
    set_tests_properties(journal_replay_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_executable(ntfs_inventory tests/ntfs_inventory.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(ntfs_inventory PRIVATE WINSEARCH_STATIC)
    target_include_directories(ntfs_inventory PRIVATE include tests)
    target_link_libraries(ntfs_inventory PRIVATE winsearch_ntfs)
    add_test(NAME ntfs_inventory COMMAND ntfs_inventory)
    add_test(NAME ntfs_inventory_live COMMAND ntfs_inventory --live-pipe)
    set_tests_properties(ntfs_inventory_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_executable(ntfs_test_daemon tests/ntfs_test_daemon.cpp)
    target_compile_features(ntfs_test_daemon PRIVATE cxx_std_23)
    target_link_libraries(ntfs_test_daemon PRIVATE Advapi32)
    set_property(TARGET ntfs_test_daemon PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_executable(ntfs_pipe_protocol tests/ntfs_pipe_protocol.cpp)
    target_compile_features(ntfs_pipe_protocol PRIVATE cxx_std_23)
    add_test(NAME ntfs_pipe_protocol COMMAND ntfs_pipe_protocol)
    add_executable(ntfs_pipe_transport tests/ntfs_pipe_transport.cpp)
    target_compile_features(ntfs_pipe_transport PRIVATE cxx_std_23)
    target_link_libraries(ntfs_pipe_transport PRIVATE Advapi32)
    add_test(NAME ntfs_pipe_transport COMMAND ntfs_pipe_transport)
    set_tests_properties(ntfs_pipe_transport PROPERTIES TIMEOUT 20)
    add_executable(ntfs_records tests/ntfs_records.cpp)
    target_link_libraries(ntfs_records PRIVATE winsearch_ntfs)
    add_test(NAME ntfs_records COMMAND ntfs_records)
    add_test(NAME bench_baseline COMMAND winsearch_bench --entries 257 --seed 42 --runs 2
        --output ${CMAKE_CURRENT_BINARY_DIR}/baseline-smoke.csv
        --fixture ${CMAKE_CURRENT_BINARY_DIR}/baseline-fixture)
    set_tests_properties(bench_baseline PROPERTIES TIMEOUT 30)
    add_executable(bench_smoke tests/bench_smoke.cpp)
    target_link_libraries(bench_smoke PRIVATE winsearch_corpus winsearch_reference)
    add_test(NAME bench_smoke COMMAND bench_smoke)
    add_executable(folder_client tests/folder_client.cpp)
    target_compile_features(folder_client PRIVATE cxx_std_23)
    add_test(NAME folder_client COMMAND folder_client $<TARGET_FILE:winsearch_find>)
    set_tests_properties(folder_client PROPERTIES TIMEOUT 30)
    add_executable(folder_walk tests/folder_walk.cpp src/windows/folder.cpp src/abi.cpp)
    target_compile_definitions(folder_walk PRIVATE WINSEARCH_STATIC)
    target_include_directories(folder_walk PRIVATE include)
    target_link_libraries(folder_walk PRIVATE winsearch_core)
    add_test(NAME folder_walk COMMAND folder_walk)
    set_tests_properties(folder_walk PROPERTIES TIMEOUT 30)
    # Compile the real ABI implementation into this executable so replacement
    # operator new exercises its allocations without adding DLL test exports.
    add_executable(cursor tests/cursor.cpp src/abi.cpp)
    target_compile_definitions(cursor PRIVATE WINSEARCH_STATIC)
    target_include_directories(cursor PRIVATE include)
    target_link_libraries(cursor PRIVATE winsearch_reference)
    add_test(NAME cursor COMMAND cursor)
    set_tests_properties(cursor PROPERTIES TIMEOUT 20)
    add_executable(cursor_c tests/cursor_c.c)
    target_link_libraries(cursor_c PRIVATE winsearch)
    add_test(NAME cursor_c COMMAND cursor_c)
    add_library(winsearch_reference STATIC tests/support/reference.cpp)
    target_link_libraries(winsearch_reference PUBLIC winsearch_core)
    target_include_directories(winsearch_reference PUBLIC tests)
    add_executable(scalar tests/scalar.cpp)
    target_link_libraries(scalar PRIVATE winsearch_reference)
    add_test(NAME scalar COMMAND scalar)
    add_executable(catalog tests/catalog.cpp)
    target_link_libraries(catalog PRIVATE winsearch_core)
    add_test(NAME catalog COMMAND catalog)
    add_executable(build_smoke tests/build_smoke.cpp $<TARGET_OBJECTS:winsearch_build_probe>)
    target_include_directories(build_smoke PRIVATE src)
    target_link_libraries(build_smoke PRIVATE winsearch)
    add_test(NAME build_smoke COMMAND build_smoke)

    add_executable(abi_smoke tests/abi_smoke.c tests/abi_smoke_cpp.cpp)
    target_link_libraries(abi_smoke PRIVATE winsearch)
    add_test(NAME abi_smoke COMMAND abi_smoke)
endif()

include(CMakePackageConfigHelpers)
install(TARGETS winsearch EXPORT libwinsearchTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/libwinsearch.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT libwinsearchTargets NAMESPACE libwinsearch::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libwinsearch)
configure_package_config_file(cmake/libwinsearchConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/libwinsearchConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libwinsearch)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/libwinsearchConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/libwinsearchConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/libwinsearchConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libwinsearch)
install(FILES examples/package/CMakeLists.txt examples/package/version.c examples/package/search.cpp
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libwinsearch/examples)
install(FILES docs/abi-exports.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/libwinsearch)
set(WINSEARCH_PACKAGE_TEST_ROOT "$ENV{TEMP}" CACHE PATH "Parent for fresh private package test directories")
if(BUILD_TESTING)
    add_test(NAME package_consumer COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR} -DCONFIG=$<CONFIG>
        -DGENERATOR_INSTANCE=${CMAKE_GENERATOR_INSTANCE}
        -DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}
        -DTEST_ROOT=${WINSEARCH_PACKAGE_TEST_ROOT}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/package_consumer.cmake)
    set_tests_properties(package_consumer PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
endif()

install(FILES LICENSE NOTICE README.md DESTINATION ${CMAKE_INSTALL_DATADIR}/libwinsearch)
install(FILES docs/release.md docs/performance.md docs/ntfs-tests.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libwinsearch/docs)
install(FILES
    docs/measurements/baseline-1.csv
    docs/measurements/baseline-1.txt
    docs/measurements/baseline-2.csv
    docs/measurements/baseline-2.txt
    docs/measurements/machine.json
    docs/measurements/parallel-100k.csv
    docs/measurements/parallel-1m.csv
    docs/measurements/parallel-prototype.zip
    docs/measurements/parallel-summary.csv
    docs/measurements/simd-100k.csv
    docs/measurements/simd-1m.csv
    docs/measurements/simd-prototype.zip
    docs/measurements/simd-summary.csv
    docs/measurements/summarize_parallel.py
    docs/measurements/summarize_simd.py
    docs/measurements/summarize_trigram.py
    docs/measurements/summarize_typing.py
    docs/measurements/trigram-100k.csv
    docs/measurements/trigram-1m.csv
    docs/measurements/trigram-costs.csv
    docs/measurements/trigram-summary.csv
    docs/measurements/typing-100k.csv
    docs/measurements/typing-1m.csv
    docs/measurements/typing-prototype.zip
    docs/measurements/typing-summary.csv
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libwinsearch/docs/measurements)
if(BUILD_TESTING)
    add_test(NAME package_manifest COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR} -DCONFIG=$<CONFIG>
        -DTEST_ROOT=${WINSEARCH_PACKAGE_TEST_ROOT}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/package_manifest.cmake)
    set_tests_properties(package_manifest PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
endif()
