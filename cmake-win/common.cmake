# settings shared by neomod, the dependency build and every dependency: include before project(), or pass with -C

# dependencies are built for a single configuration, so a build directory has exactly one
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Debug, RelWithDebInfo or Release")
endif()
set(CMAKE_CONFIGURATION_TYPES "${CMAKE_BUILD_TYPE}" CACHE STRING "" FORCE)

# also lets build-win64-wine.sh cross-compile from linux
set(CMAKE_SYSTEM_NAME Windows CACHE STRING "")
set(CMAKE_SYSTEM_PROCESSOR AMD64 CACHE STRING "")

# static runtime and static libraries
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW CACHE STRING "")
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "")
set(CMAKE_INSTALL_LIBDIR lib CACHE STRING "")

# the flags below pick the debug info format, so cmake must not add its own
set(CMAKE_POLICY_DEFAULT_CMP0141 NEW CACHE STRING "")
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "" CACHE STRING "")

# some dependencies ask for an old cmake, which would ignore CMAKE_INTERPROCEDURAL_OPTIMIZATION
set(CMAKE_POLICY_DEFAULT_CMP0069 NEW CACHE STRING "")

# speed up try compile for dependencies
set(CMAKE_TRY_COMPILE_CONFIGURATION Release CACHE STRING "")

# no exceptions
set(_flags "/utf-8 /EHs-c- /D_HAS_EXCEPTIONS=0")
set(CMAKE_C_FLAGS "${_flags}" CACHE STRING "")
set(CMAKE_CXX_FLAGS "${_flags} /Zc:__cplusplus /GR /DSOLOUD_NO_ASSERTS" CACHE STRING "")
# debug info goes into the object files (/Z7), which ccache can cache
foreach(_lang C CXX)
    set(CMAKE_${_lang}_FLAGS_DEBUG "/Z7 /Od /RTC1" CACHE STRING "")
    set(CMAKE_${_lang}_FLAGS_RELWITHDEBINFO "/Z7 /O2 /Gw /DNDEBUG" CACHE STRING "")
    set(CMAKE_${_lang}_FLAGS_RELEASE "/O2 /Gw /DNDEBUG" CACHE STRING "")
endforeach()

# only find libraries that were built here, never ones installed on the system
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER CACHE STRING "")
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY CACHE STRING "")
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY CACHE STRING "")
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY CACHE STRING "")

find_program(CCACHE_EXECUTABLE ccache)
if(CCACHE_EXECUTABLE)
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_EXECUTABLE}" CACHE STRING "")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_EXECUTABLE}" CACHE STRING "")
endif()
