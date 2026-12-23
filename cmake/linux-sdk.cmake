# Linux SDK policy is independent of the Windows distribution.
include(CMakePackageConfigHelpers)
foreach(target ffssw ffssw_linux ffssw_cache_common ffssw_core)
    target_compile_options(${target} PRIVATE
        "-fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=."
        "-fmacro-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=.")
endforeach()
install(TARGETS ffssw EXPORT libffsswTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
# Keep build-tree DWARF intact, but do not distribute absolute source/build paths.
configure_file(cmake/linux-strip.cmake.in linux-strip.cmake @ONLY)
install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/linux-strip.cmake")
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
install(FILES LICENSE NOTICE docs/abi-exports.txt
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw)
install(FILES examples/linux/CMakeLists.txt examples/linux/search.c
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw/examples/linux)
# This manifest describes relative installed paths, including the ABI symlink.
set(FFSSW_SDK_CONFIG "$<IF:$<BOOL:$<CONFIG>>,$<LOWER_CASE:$<CONFIG>>,noconfig>")
configure_file(cmake/linux-installed-files.txt.in linux-installed-files.txt.in @ONLY)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/sdk/$<CONFIG>/linux-installed-files.txt"
    INPUT "${CMAKE_CURRENT_BINARY_DIR}/linux-installed-files.txt.in")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/sdk/$<CONFIG>/linux-installed-files.txt"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/libffssw)
if(BUILD_TESTING)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    add_test(NAME linux_package COMMAND Python3::Interpreter
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/linux_package.py
        --cmake ${CMAKE_COMMAND} --build ${CMAKE_CURRENT_BINARY_DIR}
        --source ${CMAKE_CURRENT_SOURCE_DIR} --version ${PROJECT_VERSION}
        --libdir ${CMAKE_INSTALL_LIBDIR} --includedir ${CMAKE_INSTALL_INCLUDEDIR}
        --datadir ${CMAKE_INSTALL_DATADIR})
    set_tests_properties(linux_package PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    add_test(NAME linux_consumer COMMAND Python3::Interpreter
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/linux_consumer.py
        --cmake ${CMAKE_COMMAND} --build ${CMAKE_CURRENT_BINARY_DIR}
        --source ${CMAKE_CURRENT_SOURCE_DIR} --libdir ${CMAKE_INSTALL_LIBDIR}
        --datadir ${CMAKE_INSTALL_DATADIR})
    set_tests_properties(linux_consumer PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
endif()
