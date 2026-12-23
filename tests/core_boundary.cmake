cmake_minimum_required(VERSION 3.25)

# The shared source can include private core headers and these standard headers.
# The remaining index handle also uses the public C declarations.
set(allowed_headers
    algorithm array atomic cstdint expected limits memory mutex optional span stdexcept string
    string_view utility vector libffssw.h)

function(is_allowed_include result directive directory)
    if(directive MATCHES "^[ \t]*#[ \t]*include[ \t]*[<\"]([^>\"]+)[>\"]")
        set(header "${CMAKE_MATCH_1}")
        if(header IN_LIST allowed_headers)
            set(${result} TRUE PARENT_SCOPE)
            return()
        endif()
        if(header MATCHES "^[A-Za-z0-9_]+[.]h$" AND EXISTS "${directory}/${header}")
            set(${result} TRUE PARENT_SCOPE)
            return()
        endif()
    endif()
    set(${result} FALSE PARENT_SCOPE)
endfunction()

file(GLOB_RECURSE sources LIST_DIRECTORIES false "${CORE_DIR}/*.h" "${CORE_DIR}/*.cpp")
if(NOT sources)
    message(FATAL_ERROR "No shared C++ sources found in ${CORE_DIR}")
endif()
foreach(source IN LISTS sources)
    get_filename_component(directory "${source}" DIRECTORY)
    file(STRINGS "${source}" directives REGEX "^[ \t]*#[ \t]*include")
    foreach(directive IN LISTS directives)
        is_allowed_include(allowed "${directive}" "${directory}")
        if(NOT allowed)
            message(FATAL_ERROR "Forbidden shared include in ${source}: ${directive}")
        endif()
    endforeach()
endforeach()

is_allowed_include(allowed "# include <WiNdOwS.h>" "${CORE_DIR}")
if(allowed)
    message(FATAL_ERROR "The Windows SDK include control was accepted")
endif()

execute_process(COMMAND "${FIXTURE}" COMMAND_ERROR_IS_FATAL ANY)
