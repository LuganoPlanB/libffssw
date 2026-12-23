cmake_minimum_required(VERSION 3.25)
project(ffssw_example_fixture LANGUAGES C)

find_package(libffssw CONFIG REQUIRED)
add_executable(example_fixture fixture.c)
target_link_libraries(example_fixture PRIVATE libffssw::ffssw)
