cmake_minimum_required(VERSION 3.25)
set(FFSSW_VERSION "0.1.0" CACHE STRING "Semantic version used for the DLL and CMake package")
project(libffssw VERSION ${FFSSW_VERSION} DESCRIPTION "The Fastest File System Search in the West" LANGUAGES C CXX)
include(GNUInstallDirs)
option(FFSSW_ENABLE_REGEX "Enable the bounded regular expression subset" OFF)
if(FFSSW_ENABLE_REGEX)
    set_property(SOURCE src/abi.cpp APPEND PROPERTY COMPILE_DEFINITIONS FFSSW_ENABLE_REGEX)
endif()

option(FFSSW_LINUX_STATIC "Build a self-contained Linux static archive instead of the shared SDK" OFF)
if(FFSSW_LINUX_STATIC AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "FFSSW_LINUX_STATIC requires a Linux target")
endif()
if((NOT CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT
    (FFSSW_LINUX_STATIC AND CMAKE_SIZEOF_VOID_P EQUAL 4 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")) OR
   (WIN32 AND NOT MSVC) OR
   (NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "libffssw requires 64-bit Linux, static Linux armhf or Windows x64/ARM64 with MSVC")
endif()

# Probe the selected STL and language mode without capping future toolsets.
block()
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    try_compile(has_cxx23 SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/build_probe.cpp"
        CXX_STANDARD 23 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO
        NO_CACHE OUTPUT_VARIABLE probe_log)
    if(NOT has_cxx23)
        message(FATAL_ERROR "C++23 std::expected and std::span are required. "
            "Use a compiler and standard library with C++23 support.\n${probe_log}")
    endif()
endblock()

# Compile the DLL and its static dependencies with cross-module optimization.
# Use the same settings for the Release tests and benchmark executables.
if(WIN32)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    add_compile_options("$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>")
endif()

add_library(ffssw_build_probe OBJECT src/build_probe.cpp)
target_compile_features(ffssw_build_probe PRIVATE cxx_std_23)
set_target_properties(ffssw_build_probe PROPERTIES CXX_EXTENSIONS OFF)

add_library(ffssw_core STATIC src/core/catalog.cpp src/core/changes.cpp src/core/refresh.cpp)
target_include_directories(ffssw_core PRIVATE include)
target_compile_features(ffssw_core PUBLIC cxx_std_23)
target_include_directories(ffssw_core PUBLIC src)
set_target_properties(ffssw_core PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
set_target_properties(ffssw_build_probe PROPERTIES POSITION_INDEPENDENT_CODE ON)

include(CTest)

add_library(ffssw_cache_common STATIC src/cache/codec.cpp src/cache/write.cpp)
target_link_libraries(ffssw_cache_common PUBLIC ffssw_core)
set_target_properties(ffssw_cache_common PROPERTIES POSITION_INDEPENDENT_CODE ON)

function(ffssw_linux_c_tests)
    add_executable(linux_volume_c tests/linux_volume.c)
    target_compile_features(linux_volume_c PRIVATE c_std_11)
    target_link_libraries(linux_volume_c PRIVATE ffssw)
    add_test(NAME linux_volume_c COMMAND linux_volume_c)
    add_executable(linux_abi_c tests/linux_abi.c)
    target_link_libraries(linux_abi_c PRIVATE ffssw)
    target_compile_definitions(linux_abi_c PRIVATE FFSSW_EXPECT_REGEX=$<BOOL:${FFSSW_ENABLE_REGEX}>)
    target_compile_features(linux_abi_c PRIVATE c_std_11)
    add_test(NAME linux_abi_c COMMAND linux_abi_c .)
    set_tests_properties(linux_volume_c linux_abi_c PROPERTIES TIMEOUT 30)
endfunction()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(ffssw_linux STATIC src/linux/walk.cpp src/linux/source.cpp src/linux/probe.cpp src/linux/watch.cpp src/linux/watch_events.cpp src/linux/delta.cpp src/linux/watch_source.cpp src/linux/checkpoint.cpp src/linux/cache_file.cpp)
    target_link_libraries(ffssw_linux PUBLIC ffssw_core ffssw_cache_common)
    target_include_directories(ffssw_linux PUBLIC include)
    set_target_properties(ffssw_linux PROPERTIES POSITION_INDEPENDENT_CODE ON)
    set(ffssw_api_sources src/abi.cpp src/info.cpp src/linux/api.cpp)
    if(FFSSW_LINUX_STATIC)
        # A consumer should need only one archive, including the private engine.
        add_library(ffssw STATIC ${ffssw_api_sources}
            $<TARGET_OBJECTS:ffssw_linux> $<TARGET_OBJECTS:ffssw_cache_common>
            $<TARGET_OBJECTS:ffssw_core>)
        target_compile_features(ffssw PRIVATE cxx_std_23)
        target_include_directories(ffssw PUBLIC include PRIVATE src)
        target_compile_definitions(ffssw PUBLIC FFSSW_STATIC PRIVATE "FFSSW_BUILD_VERSION=\"${PROJECT_VERSION}\"")
        set_target_properties(ffssw PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
        install(TARGETS ffssw ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
        install(FILES include/libffssw.h include/libffssw.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
        if(BUILD_TESTING)
            ffssw_linux_c_tests()
        endif()
        return()
    endif()
    add_library(ffssw SHARED ${ffssw_api_sources})
    target_link_libraries(ffssw PRIVATE ffssw_linux)
    target_compile_definitions(ffssw PRIVATE "FFSSW_BUILD_VERSION=\"${PROJECT_VERSION}\"")
    target_include_directories(ffssw PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    set_target_properties(ffssw PROPERTIES CXX_EXTENSIONS OFF CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON OUTPUT_NAME ffssw VERSION ${PROJECT_VERSION} SOVERSION 2)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/docs/abi-exports.txt" ffssw_exports REGEX "^ffssw_")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/abi-exports.txt")
    string(JOIN ";\n" ffssw_export_names ${ffssw_exports})
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ffssw.exports" "{ global:\n${ffssw_export_names};\nlocal: *; };\n")
    target_link_options(ffssw PRIVATE "LINKER:--no-undefined"
        "LINKER:--version-script=${CMAKE_CURRENT_BINARY_DIR}/ffssw.exports")
    set_property(TARGET ffssw APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/ffssw.exports")
    include(cmake/linux-sdk.cmake)
endif()

if(BUILD_TESTING)
    add_executable(inventory_pages tests/inventory_pages.cpp)
    target_compile_features(inventory_pages PRIVATE cxx_std_23)
    target_link_libraries(inventory_pages PRIVATE ffssw)
    add_test(NAME inventory_pages COMMAND inventory_pages "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(inventory_pages PROPERTIES TIMEOUT 30)
    add_executable(inventory_changes tests/inventory_changes.cpp)
    target_link_libraries(inventory_changes PRIVATE ffssw ffssw_core)
    add_test(NAME inventory_changes COMMAND inventory_changes)
    set_tests_properties(inventory_changes PROPERTIES TIMEOUT 30)

    add_executable(source_entries tests/source_entries.cpp)
    target_link_libraries(source_entries PRIVATE ffssw_cache_common)
    add_test(NAME source_entries COMMAND source_entries)
    add_executable(root_selector_c tests/root_selector.c)
    target_include_directories(root_selector_c PRIVATE include)
    target_compile_features(root_selector_c PRIVATE c_std_11)
    add_test(NAME root_selector_c COMMAND root_selector_c)
    add_executable(root_selector_cpp tests/root_selector.cpp)
    target_include_directories(root_selector_cpp PRIVATE include src)
    target_compile_features(root_selector_cpp PRIVATE cxx_std_23)
    add_test(NAME root_selector_cpp COMMAND root_selector_cpp)
endif()

if(BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(linux_differential tests/linux_differential.cpp)
    target_link_libraries(linux_differential PRIVATE ffssw ffssw_linux)
    foreach(mode native off gap ext4 btrfs)
        add_test(NAME linux_differential_${mode} COMMAND linux_differential "${CMAKE_CURRENT_BINARY_DIR}/../" ${mode})
        set_tests_properties(linux_differential_${mode} PROPERTIES TIMEOUT 90 LABELS "linux;differential;${mode}")
    endforeach()
    add_library(linux_restart_hooks SHARED tests/support/linux_restart_hooks.c)
    target_link_libraries(linux_restart_hooks PRIVATE ${CMAKE_DL_LIBS})
    add_executable(linux_restart_client tests/linux_restart_client.c tests/support/linux_allocation_peak.cpp)
    target_compile_features(linux_restart_client PRIVATE c_std_11 cxx_std_23)
    target_link_libraries(linux_restart_client PRIVATE ffssw linux_restart_hooks)
    add_executable(linux_restart tests/linux_restart.cpp)
    add_dependencies(linux_restart linux_restart_client)
    target_compile_features(linux_restart PRIVATE cxx_std_23)
    add_test(NAME linux_restart COMMAND linux_restart "${CMAKE_CURRENT_BINARY_DIR}/../" "$<TARGET_FILE:linux_restart_client>")
    set_tests_properties(linux_restart PROPERTIES TIMEOUT 45)
    add_executable(linux_restore tests/linux_restore.cpp)
    target_link_libraries(linux_restore PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_restore COMMAND linux_restore "${CMAKE_CURRENT_BINARY_DIR}/../")
    set_tests_properties(linux_restore PROPERTIES TIMEOUT 30)
    add_executable(linux_checkpoint tests/linux_checkpoint.cpp)
    target_link_libraries(linux_checkpoint PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_checkpoint COMMAND linux_checkpoint "${CMAKE_CURRENT_BINARY_DIR}/../")
    set_tests_properties(linux_checkpoint PROPERTIES TIMEOUT 30)
    add_executable(linux_cache_read tests/linux_cache_read.cpp)
    target_link_libraries(linux_cache_read PRIVATE ffssw_linux)
    add_test(NAME linux_cache_read COMMAND linux_cache_read "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_cache_read PROPERTIES TIMEOUT 20)
    add_executable(linux_cache_write tests/linux_cache_write.cpp)
    target_link_libraries(linux_cache_write PRIVATE ffssw_linux)
    add_test(NAME linux_cache_write COMMAND linux_cache_write "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_cache_write PROPERTIES TIMEOUT 30)
    add_executable(linux_cache_write_no_openat2 tests/linux_cache_write.cpp src/linux/cache_file.cpp)
    target_compile_definitions(linux_cache_write_no_openat2 PRIVATE FFSSW_CACHE_NO_OPENAT2=1)
    target_link_libraries(linux_cache_write_no_openat2 PRIVATE ffssw_linux)
    add_test(NAME linux_cache_write_no_openat2 COMMAND linux_cache_write_no_openat2 "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_cache_write_no_openat2 PROPERTIES TIMEOUT 30)
    add_executable(linux_cache_read_no_openat2 tests/linux_cache_read.cpp src/linux/cache_file.cpp)
    target_compile_definitions(linux_cache_read_no_openat2 PRIVATE FFSSW_CACHE_NO_OPENAT2=1)
    target_link_libraries(linux_cache_read_no_openat2 PRIVATE ffssw_linux)
    add_test(NAME linux_cache_read_no_openat2 COMMAND linux_cache_read_no_openat2 "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_cache_read_no_openat2 PROPERTIES TIMEOUT 20)
    add_executable(linux_codec_cache tests/linux_codec_cache.cpp)
    target_link_libraries(linux_codec_cache PRIVATE ffssw_linux)
    add_test(NAME linux_codec_cache COMMAND linux_codec_cache "${CMAKE_CURRENT_BINARY_DIR}")
    add_executable(linux_cache_io tests/linux_cache_io.cpp)
    target_include_directories(linux_cache_io PRIVATE include)
    target_link_libraries(linux_cache_io PRIVATE ffssw_cache_common)
    add_test(NAME linux_cache_io COMMAND linux_cache_io)
    ffssw_linux_c_tests()
    add_executable(linux_volume_cpp tests/linux_volume.cpp)
    target_link_libraries(linux_volume_cpp PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_volume_cpp COMMAND linux_volume_cpp)
    set_tests_properties(linux_volume_cpp PROPERTIES TIMEOUT 30)
    add_executable(linux_publication tests/linux_publication.cpp)
    target_link_libraries(linux_publication PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_publication COMMAND linux_publication)
    set_tests_properties(linux_publication PROPERTIES TIMEOUT 15)
    add_executable(linux_folder_abi tests/linux_folder_abi.cpp)
    target_compile_features(linux_folder_abi PRIVATE cxx_std_23)
    target_link_libraries(linux_folder_abi PRIVATE ffssw)
    add_test(NAME linux_folder_abi COMMAND linux_folder_abi)
    set_tests_properties(linux_folder_abi PROPERTIES TIMEOUT 30)
    add_test(NAME linux_exports COMMAND ${CMAKE_COMMAND}
        "-DNM=${CMAKE_NM}" "-DLIBRARY=$<TARGET_FILE:ffssw>"
        "-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/docs/abi-exports.txt"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/linux_exports.cmake")
    add_executable(linux_query tests/linux_query.cpp src/abi.cpp)
    target_include_directories(linux_query PRIVATE include)
    target_link_libraries(linux_query PRIVATE ffssw_core)
    if(FFSSW_ENABLE_REGEX)
        target_compile_definitions(linux_query PRIVATE FFSSW_ENABLE_REGEX)
    endif()
    add_test(NAME linux_query COMMAND linux_query)
    add_executable(linux_live_refresh tests/linux_live_refresh.cpp)
    target_link_libraries(linux_live_refresh PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_live_refresh COMMAND linux_live_refresh "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_live_refresh PROPERTIES TIMEOUT 30)
    add_executable(linux_delta_commit tests/linux_delta_commit.cpp)
    target_link_libraries(linux_delta_commit PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_delta_commit COMMAND linux_delta_commit "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_delta_commit PROPERTIES TIMEOUT 30)
    add_executable(linux_delta tests/linux_delta.cpp)
    target_link_libraries(linux_delta PRIVATE ffssw_linux)
    add_test(NAME linux_delta COMMAND linux_delta "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_delta PROPERTIES TIMEOUT 30)
    add_executable(linux_watch_start tests/linux_watch_start.cpp)
    target_link_libraries(linux_watch_start PRIVATE ffssw_linux)
    add_test(NAME linux_watch_start COMMAND linux_watch_start "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_watch_start PROPERTIES TIMEOUT 30)
    add_executable(linux_watch_events tests/linux_watch_events.cpp)
    target_link_libraries(linux_watch_events PRIVATE ffssw_linux)
    add_test(NAME linux_watch_events COMMAND linux_watch_events "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_watch_events PROPERTIES TIMEOUT 30)
    add_executable(linux_walk tests/linux_walk.cpp)
    target_link_libraries(linux_walk PRIVATE ffssw_linux)
    add_test(NAME linux_walk COMMAND linux_walk "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_walk PROPERTIES TIMEOUT 30)
    add_executable(linux_batches tests/linux_batches.cpp)
    target_link_libraries(linux_batches PRIVATE ffssw_linux)
    add_test(NAME linux_batches COMMAND linux_batches "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_batches PROPERTIES TIMEOUT 30)
    add_executable(linux_probe tests/linux_probe.cpp)
    target_link_libraries(linux_probe PRIVATE ffssw_linux)
    add_test(NAME linux_probe COMMAND linux_probe "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_probe PROPERTIES TIMEOUT 30)
    add_executable(btrfs_probe tests/btrfs_probe.cpp)
    target_link_libraries(btrfs_probe PRIVATE ffssw_linux)
    add_test(NAME btrfs_probe COMMAND btrfs_probe "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(btrfs_probe PROPERTIES TIMEOUT 30)
    add_executable(btrfs_probe_no_features tests/btrfs_probe.cpp src/linux/probe.cpp)
    target_include_directories(btrfs_probe_no_features BEFORE PRIVATE tests/no_btrfs_features)
    target_link_libraries(btrfs_probe_no_features PRIVATE ffssw_linux)
    add_test(NAME btrfs_probe_no_features COMMAND btrfs_probe_no_features "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(btrfs_probe_no_features PROPERTIES TIMEOUT 30)
    set(FFSSW_TEST_BTRFS_SCRATCH "" CACHE PATH "Optional writable Btrfs scratch directory for native tests")
    set(FFSSW_TEST_BTRFS_FIXTURE "" CACHE PATH "Optional prearranged Btrfs subvolume/snapshot tree, scanned read-only")
    add_executable(linux_btrfs_live tests/linux_btrfs_live.cpp)
    target_link_libraries(linux_btrfs_live PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_btrfs_fallback COMMAND linux_btrfs_live generic "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME linux_btrfs_live COMMAND linux_btrfs_live live "${FFSSW_TEST_BTRFS_SCRATCH}" "${FFSSW_TEST_BTRFS_FIXTURE}")
    set_tests_properties(linux_btrfs_fallback linux_btrfs_live PROPERTIES TIMEOUT 30)
    set_tests_properties(linux_btrfs_live PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(ext4_flags tests/ext4_flags.cpp)
    target_link_libraries(ext4_flags PRIVATE ffssw_linux)
    add_test(NAME ext4_flags COMMAND ext4_flags "${CMAKE_CURRENT_BINARY_DIR}")
    # Compile the actual probe against a header lacking optional definitions.
    add_executable(ext4_flags_no_features tests/ext4_flags.cpp src/linux/probe.cpp)
    target_include_directories(ext4_flags_no_features BEFORE PRIVATE tests/no_ext4_features)
    target_link_libraries(ext4_flags_no_features PRIVATE ffssw_linux)
    add_test(NAME ext4_flags_no_features COMMAND ext4_flags_no_features "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(ext4_flags ext4_flags_no_features PROPERTIES TIMEOUT 30)
    add_executable(linux_ext4_live tests/linux_ext4_live.cpp)
    target_link_libraries(linux_ext4_live PRIVATE ffssw ffssw_linux)
    add_test(NAME linux_ext4_live COMMAND linux_ext4_live "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(linux_ext4_live PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
    add_executable(linux_codec tests/linux_codec.cpp)
    target_link_libraries(linux_codec PRIVATE ffssw_core)
    add_test(NAME linux_codec COMMAND linux_codec)
    add_executable(linux_policy tests/linux_policy.cpp)
    target_link_libraries(linux_policy PRIVATE ffssw_core)
    if(FFSSW_ENABLE_REGEX)
        target_compile_definitions(linux_policy PRIVATE FFSSW_ENABLE_REGEX)
    endif()
    add_test(NAME linux_policy COMMAND linux_policy)
    set_tests_properties(linux_abi_c linux_query linux_policy PROPERTIES LABELS "linux;regex")
    set_tests_properties(linux_package linux_consumer PROPERTIES LABELS "linux;sdk")
    set_tests_properties(linux_live_refresh PROPERTIES LABELS "linux;inotify;polling")
    set_tests_properties(linux_delta_commit linux_publication PROPERTIES LABELS "linux;gap-recovery")
    set_tests_properties(linux_cache_read linux_cache_read_no_openat2 linux_cache_io linux_checkpoint linux_restore linux_restart
        PROPERTIES LABELS "linux;checkpoint")
    set_tests_properties(linux_probe linux_btrfs_fallback PROPERTIES LABELS "linux;generic")
    set_tests_properties(ext4_flags ext4_flags_no_features PROPERTIES LABELS "linux;ext4;simulation")
    set_tests_properties(btrfs_probe btrfs_probe_no_features PROPERTIES LABELS "linux;btrfs;simulation")
    set_tests_properties(linux_ext4_live PROPERTIES LABELS "linux;ext4;live")
    set_tests_properties(linux_btrfs_live PROPERTIES LABELS "linux;btrfs;live")
    add_executable(core_boundary tests/core_boundary.cpp)
    target_link_libraries(core_boundary PRIVATE ffssw_core)
    add_test(NAME core_boundary COMMAND ${CMAKE_COMMAND}
        "-DCORE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/core"
        "-DFIXTURE=$<TARGET_FILE:core_boundary>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/core_boundary.cmake")
    add_executable(core_smoke tests/core_smoke.cpp)
    target_include_directories(core_smoke PRIVATE include)
    target_link_libraries(core_smoke PRIVATE ffssw_core)
    add_test(NAME core_smoke COMMAND core_smoke)
endif()

# Windows SDK installation retains its existing target graph.
if(WIN32)
enable_language(RC)
configure_file(cmake/version.rc.in version.rc @ONLY)
add_library(ffssw SHARED "${CMAKE_CURRENT_BINARY_DIR}/version.rc" src/abi.cpp src/info.cpp
    src/windows/folder.cpp src/windows/ntfs/inventory.cpp $<TARGET_OBJECTS:ffssw_build_probe>)
add_library(ffssw_windows_names STATIC src/windows/name_policy.cpp)
target_link_libraries(ffssw_windows_names PUBLIC ffssw_core)
add_library(ffssw_ntfs STATIC src/windows/ntfs/records.cpp src/windows/ntfs/volume.cpp src/windows/ntfs/journal.cpp src/windows/ntfs/publication.cpp)
target_include_directories(ffssw_ntfs PRIVATE include)
target_link_libraries(ffssw_ntfs PUBLIC ffssw_windows_names)
target_link_libraries(ffssw PRIVATE ffssw_ntfs)
target_compile_features(ffssw PRIVATE cxx_std_23)
set_target_properties(ffssw PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(ffssw PRIVATE FFSSW_BUILDING_DLL "FFSSW_BUILD_VERSION=\"${PROJECT_VERSION}\"")
target_include_directories(ffssw PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
# Do not embed an absolute build-machine PDB path in the distributed DLL.
target_link_options(ffssw PRIVATE /PDBALTPATH:ffssw.pdb
    "$<$<CONFIG:Release>:/OPT:REF;/OPT:ICF>")

add_executable(ffssw_find examples/find.c)
target_link_libraries(ffssw_find PRIVATE ffssw)

add_library(ffssw_corpus STATIC bench/corpus.cpp)
target_link_libraries(ffssw_corpus PUBLIC ffssw_windows_names)
target_include_directories(ffssw_corpus PUBLIC bench)

add_executable(ffssw_bench bench/main.cpp src/abi.cpp src/windows/folder.cpp)
target_compile_definitions(ffssw_bench PRIVATE FFSSW_STATIC)
target_include_directories(ffssw_bench PRIVATE include)
target_link_libraries(ffssw_bench PRIVATE ffssw_corpus Psapi)

add_library(ffssw_cache STATIC src/cache/file.cpp src/windows/ntfs/checkpoint.cpp)
target_link_libraries(ffssw_cache PUBLIC ffssw_cache_common ffssw_ntfs PRIVATE Advapi32)
target_include_directories(ffssw_cache PRIVATE include)
target_sources(ffssw PRIVATE src/cache/api.cpp)
target_link_libraries(ffssw PRIVATE ffssw_cache)

if(BUILD_TESTING AND CMAKE_VS_PLATFORM_NAME STREQUAL "x64")
    add_test(NAME signing_policy COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/signing_policy.ps1" -Dll "$<TARGET_FILE:ffssw>")
    add_test(NAME signing_package COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/signing_package.ps1" -Dll "$<TARGET_FILE:ffssw>")
endif()
option(FFSSW_BUILD_CLI "Build the standalone search CLI" ${BUILD_TESTING})
if(FFSSW_BUILD_CLI)
    add_executable(ffssw_search examples/cli/search.cpp)
    target_compile_features(ffssw_search PRIVATE cxx_std_23)
    set_target_properties(ffssw_search PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(ffssw_search PRIVATE ffssw)
endif()
if(BUILD_TESTING)
    add_library(ffssw_trigram STATIC bench/trigram_index.cpp)
    target_include_directories(ffssw_trigram PUBLIC bench)
    target_link_libraries(ffssw_trigram PUBLIC ffssw_windows_names)
    add_executable(trigram_bench bench/trigram.cpp src/abi.cpp)
    target_compile_definitions(trigram_bench PRIVATE FFSSW_STATIC)
    target_include_directories(trigram_bench PRIVATE include)
    target_link_libraries(trigram_bench PRIVATE ffssw_trigram ffssw_corpus Psapi)
    add_executable(trigram_diff tests/trigram_diff.cpp)
    target_link_libraries(trigram_diff PRIVATE ffssw_trigram ffssw_corpus ffssw_reference)
    add_test(NAME trigram_diff COMMAND trigram_diff)
    set_tests_properties(trigram_diff PROPERTIES TIMEOUT 60)
    add_executable(trigram_fallback tests/trigram_fallback.cpp src/abi.cpp)
    target_compile_definitions(trigram_fallback PRIVATE FFSSW_STATIC)
    target_include_directories(trigram_fallback PRIVATE include)
    target_link_libraries(trigram_fallback PRIVATE ffssw_corpus ffssw_reference)
    add_test(NAME trigram_fallback COMMAND trigram_fallback)
    add_executable(simd_fallback tests/simd_fallback.cpp src/abi.cpp)
    target_compile_definitions(simd_fallback PRIVATE FFSSW_STATIC)
    target_include_directories(simd_fallback PRIVATE include)
    target_link_libraries(simd_fallback PRIVATE ffssw_corpus ffssw_reference)
    add_test(NAME simd_fallback COMMAND simd_fallback)
    add_executable(typing_trace tests/typing_trace.cpp src/abi.cpp)
    target_compile_definitions(typing_trace PRIVATE FFSSW_STATIC)
    target_include_directories(typing_trace PRIVATE include)
    target_link_libraries(typing_trace PRIVATE ffssw_corpus)
    add_test(NAME typing_trace COMMAND typing_trace)
    set_tests_properties(typing_trace PROPERTIES TIMEOUT 30)
    add_executable(parallel_policy tests/parallel_policy.cpp src/abi.cpp)
    target_compile_definitions(parallel_policy PRIVATE FFSSW_STATIC)
    target_include_directories(parallel_policy PRIVATE include)
    target_link_libraries(parallel_policy PRIVATE ffssw_corpus)
    add_test(NAME parallel_policy COMMAND parallel_policy)
    set_tests_properties(parallel_policy PROPERTIES TIMEOUT 30)
    add_executable(cache_restore tests/cache_restore.cpp src/cache/api.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(cache_restore PRIVATE FFSSW_STATIC)
    target_include_directories(cache_restore PRIVATE include tests)
    target_link_libraries(cache_restore PRIVATE ffssw_cache ffssw_corpus)
    add_test(NAME cache_restore COMMAND cache_restore)
    add_executable(decoder_properties tests/decoder_properties.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(decoder_properties PRIVATE FFSSW_STATIC)
    target_include_directories(decoder_properties PRIVATE include tests)
    target_link_libraries(decoder_properties PRIVATE ffssw_cache)
    add_test(NAME decoder_properties COMMAND decoder_properties)
    set_tests_properties(decoder_properties PROPERTIES TIMEOUT 30)
    add_executable(source_restore tests/source_restore.cpp src/abi.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(source_restore PRIVATE FFSSW_STATIC)
    target_include_directories(source_restore PRIVATE include tests)
    target_link_libraries(source_restore PRIVATE ffssw_cache)
    add_test(NAME source_restore COMMAND source_restore)
    add_executable(query_filters tests/query_filters.cpp src/abi.cpp src/windows/folder.cpp
        src/windows/ntfs/inventory.cpp)
    target_compile_definitions(query_filters PRIVATE FFSSW_STATIC)
    target_include_directories(query_filters PRIVATE include tests)
    target_link_libraries(query_filters PRIVATE ffssw_cache ffssw_reference)
    add_test(NAME query_filters COMMAND query_filters)
    add_executable(query_terms tests/query_terms.cpp src/abi.cpp)
    target_compile_definitions(query_terms PRIVATE FFSSW_STATIC)
    target_include_directories(query_terms PRIVATE include)
    target_link_libraries(query_terms PRIVATE ffssw_windows_names)
    add_test(NAME query_terms COMMAND query_terms)
    add_executable(query_wildcards tests/query_wildcards.cpp src/abi.cpp)
    target_compile_definitions(query_wildcards PRIVATE FFSSW_STATIC)
    target_include_directories(query_wildcards PRIVATE include)
    target_link_libraries(query_wildcards PRIVATE ffssw_windows_names)
    add_test(NAME query_wildcards COMMAND query_wildcards)
    set_tests_properties(query_wildcards PROPERTIES TIMEOUT 10)
    add_executable(query_regex tests/query_regex.cpp src/abi.cpp)
    target_compile_definitions(query_regex PRIVATE FFSSW_STATIC)
    target_include_directories(query_regex PRIVATE include)
    target_link_libraries(query_regex PRIVATE ffssw_windows_names)
    add_test(NAME query_regex COMMAND query_regex $<BOOL:${FFSSW_ENABLE_REGEX}>)
    set_tests_properties(query_regex PROPERTIES TIMEOUT 10)
    add_test(NAME cache_restore_live COMMAND cache_restore --live)
    set_tests_properties(cache_restore_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_executable(cache_write tests/cache_write.cpp)
    target_link_libraries(cache_write PRIVATE ffssw_cache)
    add_test(NAME cache_write COMMAND cache_write)
    add_executable(handle_ownership tests/handle_ownership.cpp)
    target_link_libraries(handle_ownership PRIVATE ffssw_cache)
    add_test(NAME handle_ownership COMMAND handle_ownership)
    set_tests_properties(handle_ownership PROPERTIES TIMEOUT 30)
    add_executable(cpp_ownership tests/cpp_ownership.cpp)
    target_compile_features(cpp_ownership PRIVATE cxx_std_23)
    target_compile_definitions(cpp_ownership PRIVATE FFSSW_STATIC)
    target_include_directories(cpp_ownership PRIVATE include)
    add_test(NAME cpp_ownership COMMAND cpp_ownership)
    add_executable(cpp_iteration tests/cpp_iteration.cpp src/abi.cpp)
    target_compile_definitions(cpp_iteration PRIVATE FFSSW_STATIC)
    target_include_directories(cpp_iteration PRIVATE include)
    target_link_libraries(cpp_iteration PRIVATE ffssw_windows_names)
    add_test(NAME cpp_iteration COMMAND cpp_iteration)
    add_executable(cache_cleanup tests/cache_cleanup.cpp)
    target_link_libraries(cache_cleanup PRIVATE ffssw_cache)
    add_test(NAME cache_cleanup COMMAND cache_cleanup)
    set_tests_properties(cache_cleanup PROPERTIES TIMEOUT 30)
    add_executable(journal_live tests/journal_live.cpp src/abi.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(journal_live PRIVATE FFSSW_STATIC)
    target_include_directories(journal_live PRIVATE include tests)
    target_link_libraries(journal_live PRIVATE ffssw_ntfs)
    add_test(NAME journal_live COMMAND journal_live)
    add_executable(source_refresh tests/source_refresh.cpp src/abi.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(source_refresh PRIVATE FFSSW_STATIC)
    target_include_directories(source_refresh PRIVATE include tests)
    target_link_libraries(source_refresh PRIVATE ffssw_ntfs)
    add_test(NAME source_refresh COMMAND source_refresh)
    add_executable(delta_equivalence tests/delta_equivalence.cpp src/abi.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(delta_equivalence PRIVATE FFSSW_STATIC)
    target_include_directories(delta_equivalence PRIVATE include tests)
    target_link_libraries(delta_equivalence PRIVATE ffssw_ntfs)
    add_test(NAME delta_equivalence COMMAND delta_equivalence)
    set_tests_properties(delta_equivalence PROPERTIES TIMEOUT 30)
    add_executable(ffssw_delta_measure bench/delta.cpp src/abi.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(ffssw_delta_measure PRIVATE FFSSW_STATIC
        "FFSSW_MEASURE_CONFIG=\"$<CONFIG>\"")
    target_include_directories(ffssw_delta_measure PRIVATE include tests)
    target_link_libraries(ffssw_delta_measure PRIVATE ffssw_ntfs Psapi)
    add_test(NAME cancel_publish COMMAND journal_live --cancel-publish)
    set_tests_properties(cancel_publish PROPERTIES TIMEOUT 20)
    add_test(NAME journal_live_ntfs COMMAND journal_live --live)
    set_tests_properties(journal_live journal_live_ntfs PROPERTIES TIMEOUT 120)
    set_tests_properties(journal_live_ntfs PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(journal_replay tests/journal_replay.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(journal_replay PRIVATE FFSSW_STATIC)
    target_include_directories(journal_replay PRIVATE include tests)
    target_link_libraries(journal_replay PRIVATE ffssw_ntfs)
    add_test(NAME journal_replay COMMAND journal_replay)
    set_tests_properties(journal_replay PROPERTIES TIMEOUT 30)
    add_test(NAME journal_replay_live COMMAND journal_replay --live)
    set_tests_properties(journal_replay_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_executable(ntfs_inventory tests/ntfs_inventory.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(ntfs_inventory PRIVATE FFSSW_STATIC)
    target_include_directories(ntfs_inventory PRIVATE include tests)
    target_link_libraries(ntfs_inventory PRIVATE ffssw_ntfs)
    add_test(NAME ntfs_inventory COMMAND ntfs_inventory)
    add_executable(inventory_cancel tests/inventory_cancel.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(inventory_cancel PRIVATE FFSSW_STATIC)
    target_include_directories(inventory_cancel PRIVATE include tests)
    target_link_libraries(inventory_cancel PRIVATE ffssw_ntfs)
    add_test(NAME inventory_cancel COMMAND inventory_cancel)
    add_test(NAME ntfs_inventory_live COMMAND ntfs_inventory --live-pipe)
    add_test(NAME ntfs_live_preflight_missing_reader COMMAND ntfs_inventory --preflight-missing-reader)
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
    target_link_libraries(ntfs_records PRIVATE ffssw_ntfs)
    add_test(NAME ntfs_records COMMAND ntfs_records)
    add_test(NAME bench_baseline COMMAND ffssw_bench --entries 257 --seed 42 --runs 2
        --output ${CMAKE_CURRENT_BINARY_DIR}/baseline-smoke.csv
        --fixture ${CMAKE_CURRENT_BINARY_DIR}/baseline-fixture)
    set_tests_properties(bench_baseline PROPERTIES TIMEOUT 30)
    add_executable(bench_smoke tests/bench_smoke.cpp)
    target_link_libraries(bench_smoke PRIVATE ffssw_corpus ffssw_reference)
    add_test(NAME bench_smoke COMMAND bench_smoke)
    add_executable(bench_fixture tests/bench_fixture.cpp)
    target_link_libraries(bench_fixture PRIVATE ffssw_corpus)
    add_test(NAME bench_fixture COMMAND bench_fixture)
    set_tests_properties(bench_fixture PROPERTIES TIMEOUT 60)
    add_test(NAME bench_fixture_live COMMAND ntfs_inventory --bench-live)
    set_tests_properties(bench_fixture_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_executable(ffssw_measure bench/measure.cpp src/abi.cpp src/windows/folder.cpp
        src/windows/ntfs/inventory.cpp)
    target_compile_definitions(ffssw_measure PRIVATE FFSSW_STATIC
        "FFSSW_MEASURE_CONFIG=\"$<CONFIG>\"")
    target_include_directories(ffssw_measure PRIVATE include tests)
    target_link_libraries(ffssw_measure PRIVATE ffssw_corpus ffssw_cache Psapi)
    add_executable(folder_client tests/folder_client.cpp)
    target_compile_features(folder_client PRIVATE cxx_std_23)
    add_executable(path_reuse_client tests/path_reuse_client.c)
    target_link_libraries(path_reuse_client PRIVATE ffssw)
    add_test(NAME folder_client COMMAND folder_client $<TARGET_FILE:ffssw_find>
        $<TARGET_FILE:path_reuse_client>)
    set_tests_properties(folder_client PROPERTIES TIMEOUT 30)
    add_executable(folder_walk tests/folder_walk.cpp src/windows/folder.cpp src/abi.cpp)
    target_compile_definitions(folder_walk PRIVATE FFSSW_STATIC)
    target_include_directories(folder_walk PRIVATE include)
    target_link_libraries(folder_walk PRIVATE ffssw_windows_names)
    add_test(NAME folder_walk COMMAND folder_walk)
    set_tests_properties(folder_walk PROPERTIES TIMEOUT 30)
    # Compile the real ABI implementation into this executable so replacement
    # operator new exercises its allocations without adding DLL test exports.
    add_executable(cursor tests/cursor.cpp src/abi.cpp)
    target_compile_definitions(cursor PRIVATE FFSSW_STATIC)
    target_include_directories(cursor PRIVATE include)
    target_link_libraries(cursor PRIVATE ffssw_reference ffssw_windows_names)
    add_test(NAME cursor COMMAND cursor)
    set_tests_properties(cursor PROPERTIES TIMEOUT 20)
    add_executable(path_reuse tests/path_reuse.cpp)
    target_link_libraries(path_reuse PRIVATE ffssw_core)
    add_test(NAME path_reuse COMMAND path_reuse)
    add_executable(cursor_c tests/cursor_c.c)
    target_link_libraries(cursor_c PRIVATE ffssw)
    add_test(NAME cursor_c COMMAND cursor_c)
    add_library(ffssw_reference STATIC tests/support/reference.cpp)
    target_link_libraries(ffssw_reference PUBLIC ffssw_core)
    target_include_directories(ffssw_reference PUBLIC tests)
    add_executable(scalar tests/scalar.cpp)
    target_link_libraries(scalar PRIVATE ffssw_reference ffssw_windows_names)
    add_test(NAME scalar COMMAND scalar)
    add_executable(catalog tests/catalog.cpp)
    target_link_libraries(catalog PRIVATE ffssw_windows_names)
    add_test(NAME catalog COMMAND catalog)
    add_executable(layout_limits tests/layout_limits.cpp)
    target_link_libraries(layout_limits PRIVATE ffssw_core)
    add_test(NAME layout_limits COMMAND layout_limits)
    add_executable(names_windows tests/names_windows.cpp)
    target_link_libraries(names_windows PRIVATE ffssw_windows_names)
    add_test(NAME names_windows COMMAND names_windows)
    add_executable(core_boundary tests/core_boundary.cpp)
    target_link_libraries(core_boundary PRIVATE ffssw_core)
    add_test(NAME core_boundary COMMAND ${CMAKE_COMMAND}
        "-DCORE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/core"
        "-DFIXTURE=$<TARGET_FILE:core_boundary>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/core_boundary.cmake")
    add_executable(source_batches tests/source_batches.cpp src/windows/folder.cpp
        src/windows/ntfs/inventory.cpp src/abi.cpp)
    target_compile_definitions(source_batches PRIVATE FFSSW_STATIC)
    target_include_directories(source_batches PRIVATE include)
    target_link_libraries(source_batches PRIVATE ffssw_ntfs)
    add_test(NAME source_batches COMMAND source_batches)
    add_executable(ingestion_peak tests/ingestion_peak.cpp src/windows/ntfs/inventory.cpp)
    target_compile_definitions(ingestion_peak PRIVATE FFSSW_STATIC)
    target_include_directories(ingestion_peak PRIVATE include tests)
    target_link_libraries(ingestion_peak PRIVATE ffssw_ntfs)
    add_test(NAME ingestion_peak COMMAND ingestion_peak)
    add_executable(build_smoke tests/build_smoke.cpp $<TARGET_OBJECTS:ffssw_build_probe>)
    target_include_directories(build_smoke PRIVATE src)
    target_link_libraries(build_smoke PRIVATE ffssw)
    add_test(NAME build_smoke COMMAND build_smoke)

    add_executable(abi_smoke tests/abi_smoke.c tests/abi_smoke_cpp.cpp tests/abi/floor.c)
    target_compile_features(abi_smoke PRIVATE c_std_11)
    target_link_libraries(abi_smoke PRIVATE ffssw)
    add_test(NAME abi_smoke COMMAND abi_smoke)
    add_executable(api_info tests/api_info.c)
    target_compile_features(api_info PRIVATE c_std_11)
    target_link_libraries(api_info PRIVATE ffssw)
    add_test(NAME api_info COMMAND api_info "${PROJECT_VERSION}")
    set_tests_properties(api_info PROPERTIES TIMEOUT 20)
    add_executable(api_snapshot tests/api_snapshot.cpp)
    target_link_libraries(api_snapshot PRIVATE ffssw ffssw_core)
    add_test(NAME api_snapshot COMMAND api_snapshot)
    set_tests_properties(api_snapshot PROPERTIES TIMEOUT 20)
endif()

include(CMakePackageConfigHelpers)
install(TARGETS ffssw EXPORT libffsswTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/libffssw.h include/libffssw.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT libffsswTargets NAMESPACE libffssw::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libffssw)
configure_package_config_file(cmake/libffsswConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/libffsswConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libffssw)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/libffsswConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/libffsswConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/libffsswConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libffssw)
install(FILES examples/package/CMakeLists.txt examples/package/version.c examples/package/search.cpp
    examples/package/search_cpp23.cpp
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw/examples)
install(FILES docs/abi-exports.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw)
set(FFSSW_PACKAGE_TEST_ROOT "$ENV{TEMP}" CACHE PATH "Parent for fresh private package test directories")
if(BUILD_TESTING)
    set(FFSSW_ABI_FLOOR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/out/github/v0.2.1"
        CACHE PATH "Directory with the pinned v0.2.1 SDK ZIP archives")
    set(FFSSW_ABI_STABLE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/out/github/latest"
        CACHE PATH "Directory with the acquired previous stable SDK and receipt")
    add_test(NAME abi_previous COMMAND ${CMAKE_COMMAND}
        -DCONFIG=$<CONFIG> -DCANDIDATE=$<TARGET_FILE:ffssw>
        -DGENERATOR=${CMAKE_GENERATOR} -DPLATFORM=${CMAKE_VS_PLATFORM_NAME}
        -DGENERATOR_INSTANCE=${CMAKE_GENERATOR_INSTANCE}
        -DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}
        -DTEST_ROOT=${FFSSW_PACKAGE_TEST_ROOT} -DFLOOR_DIR=${FFSSW_ABI_FLOOR_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/abi_previous.cmake)
    set_tests_properties(abi_previous PROPERTIES TIMEOUT 120)

    get_filename_component(linker_directory "${CMAKE_LINKER}" DIRECTORY)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    if(CMAKE_VS_PLATFORM_NAME STREQUAL "x64")
        option(FFSSW_REQUIRE_LANGUAGE_EXAMPLES "Require optional language toolchains for example tests" OFF)
        find_program(FFSSW_EXAMPLE_RUSTC NAMES rustc)
        find_program(FFSSW_EXAMPLE_DOTNET NAMES dotnet)
        if(FFSSW_REQUIRE_LANGUAGE_EXAMPLES)
            if(NOT EXISTS "${FFSSW_EXAMPLE_RUSTC}")
                message(FATAL_ERROR "The Rust example test requires rustc.")
            endif()
            if(NOT EXISTS "${FFSSW_EXAMPLE_DOTNET}")
                message(FATAL_ERROR "The C# example test requires dotnet.")
            endif()
        endif()
        function(add_installed_example language source)
            add_test(NAME example_${language} COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/example_installed.py"
                "--cmake=${CMAKE_COMMAND}" "--build=${CMAKE_CURRENT_BINARY_DIR}"
                "--config=$<CONFIG>" "--source=${CMAKE_CURRENT_SOURCE_DIR}/examples/${source}"
                "--fixture=${CMAKE_CURRENT_SOURCE_DIR}/tests/examples"
                "--test-root=${FFSSW_PACKAGE_TEST_ROOT}" "--generator=${CMAKE_GENERATOR}"
                "--generator-instance=${CMAKE_GENERATOR_INSTANCE}"
                "--generator-toolset=${CMAKE_GENERATOR_TOOLSET}"
                "--language=${language}" ${ARGN})
            set_tests_properties(example_${language} PROPERTIES TIMEOUT 120)
            if(NOT FFSSW_REQUIRE_LANGUAGE_EXAMPLES)
                set_tests_properties(example_${language} PROPERTIES SKIP_RETURN_CODE 77)
            endif()
        endfunction()
        add_installed_example(python python/search.py)
        add_installed_example(rust rust/search.rs "--tool=${FFSSW_EXAMPLE_RUSTC}"
            "--msvc-linker=${CMAKE_LINKER}")
        add_installed_example(dotnet dotnet "--tool=${FFSSW_EXAMPLE_DOTNET}")
    endif()
    if(TARGET ffssw_search)
        add_test(NAME cli_search COMMAND Python3::Interpreter
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_search.py"
            "$<TARGET_FILE:ffssw_search>" "$<TARGET_FILE:ffssw>" "${FFSSW_PACKAGE_TEST_ROOT}")
        set_tests_properties(cli_search PROPERTIES TIMEOUT 30)
        if(CMAKE_VS_PLATFORM_NAME STREQUAL "x64")
            add_test(NAME cli_installed COMMAND Python3::Interpreter
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_installed.py"
                "--cmake=${CMAKE_COMMAND}" "--build=${CMAKE_CURRENT_BINARY_DIR}"
                "--config=$<CONFIG>" "--source=${CMAKE_CURRENT_SOURCE_DIR}/examples/cli"
                "--test-root=${FFSSW_PACKAGE_TEST_ROOT}" "--generator=${CMAKE_GENERATOR}"
                "--platform=${CMAKE_VS_PLATFORM_NAME}"
                "--generator-instance=${CMAKE_GENERATOR_INSTANCE}"
                "--generator-toolset=${CMAKE_GENERATOR_TOOLSET}")
            set_tests_properties(cli_installed PROPERTIES TIMEOUT 120)
        endif()
    endif()
    add_test(NAME bench_compare COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/bench/compare.py" --self-test $<TARGET_FILE:ffssw_measure>)
    set_tests_properties(bench_compare PROPERTIES TIMEOUT 120)
    string(TOLOWER "${CMAKE_VS_PLATFORM_NAME}" abi_arch)
    add_test(NAME abi_upgrade COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/abi/upgrade.py"
        "--cmake=${CMAKE_COMMAND}" "--generator=${CMAKE_GENERATOR}"
        "--generator-instance=${CMAKE_GENERATOR_INSTANCE}" "--generator-toolset=${CMAKE_GENERATOR_TOOLSET}"
        "--config=$<CONFIG>" "--arch=${abi_arch}" "--dumpbin=${linker_directory}/dumpbin.exe"
        "--include=${CMAKE_CURRENT_SOURCE_DIR}/include" "--dll=$<TARGET_FILE:ffssw>"
        "--manifest=${CMAKE_CURRENT_SOURCE_DIR}/docs/abi-exports.txt"
        "--sdk-directory=${FFSSW_ABI_STABLE_DIR}" "--test-root=${FFSSW_PACKAGE_TEST_ROOT}")
    set_tests_properties(abi_upgrade PROPERTIES TIMEOUT 120)

    add_test(NAME package_consumer COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR} -DCONFIG=$<CONFIG>
        -DGENERATOR=${CMAKE_GENERATOR}
        -DPLATFORM=${CMAKE_VS_PLATFORM_NAME}
        -DTOOL_DIR=${linker_directory}
        -DGENERATOR_INSTANCE=${CMAKE_GENERATOR_INSTANCE}
        -DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}
        -DTEST_ROOT=${FFSSW_PACKAGE_TEST_ROOT}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/package_consumer.cmake)
    set_tests_properties(package_consumer PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
endif()

install(FILES LICENSE NOTICE README.md DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw)
install(FILES docs/release.md docs/performance.md docs/ntfs-tests.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw/docs)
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
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw/docs/measurements)
if(BUILD_TESTING)
    add_test(NAME package_manifest COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR} -DCONFIG=$<CONFIG>
        -DTEST_ROOT=${FFSSW_PACKAGE_TEST_ROOT}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/package_manifest.cmake)
    set_tests_properties(package_manifest PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
endif()
endif() # WIN32: providers, clients, tests and SDK packaging
