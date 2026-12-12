# Dependency versions, URLs and hashes come from deps.lock at the repository root, shared with the autotools build.

# read deps.lock into variables of the same names (values only use $(NAME) and $(subst from,to,text), see deps.lock)
set(DEPS_LOCK "${CMAKE_CURRENT_LIST_DIR}/../deps.lock")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DEPS_LOCK}")
file(STRINGS "${DEPS_LOCK}" _deps_lock_lines REGEX "^[A-Za-z0-9_]+ *:=")
foreach(_line IN LISTS _deps_lock_lines)
    string(REGEX MATCH "^([A-Za-z0-9_]+) *:= *(.*)$" _ "${_line}")
    set(_name "${CMAKE_MATCH_1}")
    set(_value "${CMAKE_MATCH_2}")
    while(_value MATCHES "\\$\\(([A-Za-z0-9_]+)\\)")
        if(NOT DEFINED ${CMAKE_MATCH_1})
            message(FATAL_ERROR "deps.lock: ${_name} uses $(${CMAKE_MATCH_1}), which isn't defined before it")
        endif()
        string(REPLACE "${CMAKE_MATCH_0}" "${${CMAKE_MATCH_1}}" _value "${_value}")
    endwhile()
    while(_value MATCHES "\\$\\(subst ([^,]*),([^,]*),([^()]*)\\)")
        string(REPLACE "${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}" _substituted "${CMAKE_MATCH_3}")
        string(REPLACE "${CMAKE_MATCH_0}" "${_substituted}" _value "${_value}")
    endwhile()
    set(${_name} "${_value}")
endforeach()

# ExternalProject_Add for the deps.lock entry named like dep_name in upper case, downloaded into the shared cache
function(add_external_project dep_name)
    string(TOUPPER "${dep_name}" _dep)
    separate_arguments(_urls UNIX_COMMAND "${${_dep}_URL}")
    ExternalProject_Add(${dep_name}_external
        URL ${_urls}
        URL_HASH SHA256=${${_dep}_SHA256}
        DOWNLOAD_DIR ${DEPS_CACHE}/${dep_name}
        ${ARGN}
    )
endfunction()
