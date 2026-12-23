cmake_minimum_required(VERSION 3.25)
project(ffssw_search LANGUAGES CXX)

find_package(libffssw CONFIG REQUIRED)
add_executable(ffssw_search search.cpp)
target_compile_features(ffssw_search PRIVATE cxx_std_23)
set_target_properties(ffssw_search PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(ffssw_search PRIVATE libffssw::ffssw)
